import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

Item {
    id: root

    required property var editorVm
    required property var viewport3d

    // §6 topbar/viewport-toolbar audit (2026-12-18): width of the opaque
    // right-side overlay (the AI chat sidebar, main.qml anchors.right z:50)
    // that covers the viewport's right edge below the 70px topbar. The
    // floating strip must fit AND center inside the remaining visible area:
    // centered on the raw viewport it ran under the panel and its right-end
    // buttons (Measure/Emboss/Brim ears) were unclickable whenever chat was
    // open, at every window width.
    property real rightOverlayWidth: 0

    // 2026-10-09 upstream re-alignment: the viewport carries ONE floating,
    // content-width strip pinned top-center, holding the upstream main
    // toolbar and the gizmo row that continues right after it. Upstream
    // anchors the main toolbar with Layout::Horizontal + VO_Top + border 4
    // (GLCanvas3D.cpp:6845-6847), and the gizmo overlay renders on the same
    // top row starting at main_toolbar_offset + main_toolbar_width +
    // separator_width (GLGizmosManager.cpp do_render_overlay); the reference
    // strip spans ~985..2035 of the 2560px prepare shot, i.e. centered over
    // the viewport at content width. The former full-width flush dock (U09
    // G1) and the right-edge gizmo rail with its "More tools" expander (U09
    // G8) are retired under the 2026-10-07 "layout follows upstream"
    // ruling -- upstream has no rail and no expander: every selectable
    // gizmo is always visible.
    readonly property int viewportToolbarHeight: 58
    // Upstream main-toolbar button box = GLToolbar::Default_Icons_Size
    // (GLToolbar.cpp:236) with set_gap_size(4) (GLCanvas3D.cpp:6854).
    readonly property int targetToolbarButtonSize: 40
    readonly property int toolbarGap: 5
    // Floating toolbar surface separated cleanly from both light and dark
    // viewport backgrounds (matching the reference rounded toolbar capsule).
    readonly property color actionToolbarSurface: Theme.bgFloating
    // TBLC (2026-10-20): the upstream icon assets are two-tone for a LIGHT
    // toolbar surface (glyph #2b3436 + teal #009688) -- on the dark strip
    // the glyph body matched the surface and the icons vanished. The dark/
    // variants remap the body to textSecondary and the accent to the brand
    // green; the base files remain the light-theme set (Theme.isDark flips
    // with the theme and re-resolves every iconSource binding).
    readonly property string iconBase: "qrc:/qml/assets/icons/"
                                       + (Theme.isDark ? "dark/" : "")

    signal addModelRequested()
    signal sliceRequested()
    // vp-3: variable layer height entry (upstream "layersediting" toolbar
    // item, GLCanvas3D.cpp:6970-6990). The page opens its layer-height
    // editor on this signal.
    signal layersEditingRequested()

    // 2026-12-19 UI review (P0): the fit-by-scale fallback had no floor, so a
    // 1100px window with the AI sidebar open scaled the strip to ~0.3x
    // (13px icons, unusable hit targets). Upstream guards only the degenerate
    // case (GLCanvas3D.cpp:10223 "for protect"), but its window has no
    // overlay occupying the canvas. The strip now floors at 0.8 (32px
    // buttons) and the surplus scrolls horizontally inside the visible area
    // instead of shrinking the artwork further.
    readonly property real minToolbarScale: 0.8

    function canUseGizmo(mode) {
        return !!root.editorVm && ((root.editorVm.availableGizmoMask & (1 << mode)) !== 0)
    }

    function gizmoStatus(mode) {
        return root.editorVm ? root.editorVm.gizmoStatusText(mode) : qsTr("Backend unavailable")
    }

    function gizmoTip(text, mode) {
        // The "tool unusable" reason is only meaningful when the tool can't
        // activate. canUseGizmo reads the same VM gate whose "Ready" status
        // gizmoStatusText encodes, so the tooltip never string-compares the
        // backend's English literal (it broke under translation).
        var status = root.gizmoStatus(mode)
        return root.canUseGizmo(mode) ? text : text + " - " + status
    }

    function activateGizmo(mode) {
        if (root.viewport3d && root.canUseGizmo(mode))
            root.viewport3d.gizmoMode = mode
    }

    // vp-3 (TOOLICONS): one dedicated icon per tool, OrcaSlicer's own assets
    // VERBATIM from third_party/OrcaSlicer/resources/images (2026-11-04 user
    // ruling: the whole strip uses Orca's art). base/ = upstream X.svg
    // (light), dark/ = upstream X_dark.svg, accent/ = X_dark drawn entirely
    // in Orca's teal #009688 (active gizmo state). MmuSegmentation/FuzzySkin
    // map to their dedicated upstream art (mmu_segmentation/fuzzy_skin_paint).
    function iconForTool(toolId, accentVariant) {
        const base = accentVariant
                ? "qrc:/qml/assets/icons/accent/"
                : root.iconBase
        switch (toolId) {
        case GLViewport.GizmoMove:
            return base + "toolbar_move.svg"
        case GLViewport.GizmoRotate:
            return base + "toolbar_rotate.svg"
        case GLViewport.GizmoScale:
            return base + "toolbar_scale.svg"
        case GLViewport.GizmoFlatten:
            return base + "toolbar_flatten.svg"
        case GLViewport.GizmoCut:
            return base + "toolbar_cut.svg"
        case GLViewport.GizmoSupportPaint:
            return base + "toolbar_support.svg"
        case GLViewport.GizmoSeamPaint:
            return base + "toolbar_seam.svg"
        case GLViewport.GizmoMeshBoolean:
            return base + "toolbar_meshboolean.svg"
        case GLViewport.GizmoEmboss:
            return base + "toolbar_text.svg"
        case GLViewport.GizmoMeasure:
            return base + "toolbar_measure.svg"
        case GLViewport.GizmoMmuSegmentation:
            // 2026-10-27: upstream's own assets (resources/images) replace
            // the generic box fallback — MmuSegmentation and FuzzySkin both
            // have dedicated upstream art.
            return base + "toolbar_mmu_segmentation.svg"
        case GLViewport.GizmoFuzzySkin:
            return base + "toolbar_fuzzy_skin_paint.svg"
        case GLViewport.GizmoTextureDisplacement:
            // B5-B: the displacement gizmo; upstream has no dedicated icon
            // in our asset mirror, reuse the texture/heightmap-style box
            // fallback with the accent variant path.
            return base + "toolbar_texture_displacement.svg"
        case GLViewport.GizmoVariableLayerHeight:
            return base + "toolbar_variable_layer_height.svg"
        case GLViewport.GizmoBrimEars:
            return base + "toolbar_brimears.svg"
        default:
            return base + "toolbar_box.svg"
        }
    }

    // U09 (G10, GLCanvas3D.cpp:6888-6936): orient/arrange pop the
    // upstream-scope menus instead of acting blindly; every entry routes to
    // a live EditorViewModel call.
    CxMenu {
        id: orientMenu

        CxMenuItem {
            text: qsTr("Auto orient all/selected objects") + " [Q]"
            enabled: root.editorVm && root.editorVm.canTransformSelection
            onTriggered: root.editorVm.autoOrientSelected()
        }
        CxMenuItem {
            // Upstream [Shift+Q] "Auto orient all objects on current plate".
            // EditorViewModel has no plate-scope orient primitive;
            // autoOrientContextPlate (EditorViewModel.cpp:8465) realizes the
            // same scope as selectAllOnPlate + autoOrientSelected -- composed
            // here against currentPlateIndex (the toolbar has no context
            // plate). Selection replacement matches that upstream pattern.
            text: qsTr("Auto orient all objects on current plate") + " [Shift+Q]"
            enabled: root.editorVm && root.editorVm.canArrangeObjects
            onTriggered: {
                if (!root.editorVm)
                    return
                root.editorVm.selectAllOnPlate(root.editorVm.currentPlateIndex)
                root.editorVm.autoOrientSelected()
            }
        }
    }

    CxMenu {
        id: arrangeMenu

        CxMenuItem {
            text: qsTr("Arrange all objects") + " [A]"
            enabled: root.editorVm && root.editorVm.canArrangeObjects
            onTriggered: root.editorVm.arrangeAllObjects()
        }
        CxMenuItem {
            // Upstream [Shift+A] "Arrange objects on selected plates"
            // (GLCanvas3D.cpp:6906). The Qt single-plate context maps the
            // selected-plate set to currentPlateIndex
            // (EditorViewModel.h:1446 arrangePlate).
            text: qsTr("Arrange objects on selected plates") + " [Shift+A]"
            enabled: root.editorVm && root.editorVm.canArrangeObjects
            onTriggered: if (root.editorVm) root.editorVm.arrangePlate(root.editorVm.currentPlateIndex)
        }
        CxMenuItem {
            // AU-1: background arrangement is cancellable; the computed
            // layout is discarded and the model left untouched on cancel.
            text: qsTr("Cancel arrangement")
            visible: root.editorVm && root.editorVm.arranging
            onTriggered: if (root.editorVm) root.editorVm.cancelArrange()
        }
    }

    // 2026-12-19 W8 capture review (P0): the overflow indicator. The stock
    // attached ScrollBar was AsNeeded + transient — it only paints during an
    // active drag and the strip is click-driven, so a clipped strip showed no
    // affordance at all (viewport_prepare_1100x720_ai.png). The viewport is
    // now the strip height plus a transparent 12px band reserved below the
    // capsule: the indicator lives in that band, so it never covers a button
    // and the canvas clicks pass straight through the empty area. The strip
    // Rectangle itself stays viewportToolbarHeight (58).
    readonly property int scrollIndicatorZone: 12

    // The single floating strip: upstream nine-button main toolbar, then the
    // separator toolbar (GLCanvas3D.cpp:6938 _init_separator_toolbar), then
    // the gizmo row. The Flickable hosts the strip inside the visible area
    // (viewport minus the AI chat overlay): up to the 0.8 scale floor the
    // strip keeps the upstream fit-to-canvas behavior
    // (GLCanvas3D::_check_and_update_toolbar_icon_scale); past the floor the
    // surplus scrolls instead of shrinking icons into unusable targets.
    Flickable {
        id: toolbarFlick
        // 2026-12-19 UI review (P0): visible-viewport probe carrier for the
        // shell's toolbar reachability checks.
        objectName: "prepareToolbarViewport"
        anchors.top: parent.top
        anchors.topMargin: 8
        anchors.horizontalCenter: parent.horizontalCenter
        // Scale shrinks symmetrically around the item center, so shifting the
        // anchor center left by half the overlay lands the strip exactly in
        // the visible area's center (viewport minus the chat panel).
        anchors.horizontalCenterOffset: -root.rightOverlayWidth / 2
        width: Math.max(0, Math.min(root.width - 16,
                                    root.width - 16 - root.rightOverlayWidth))
        height: root.viewportToolbarHeight + root.scrollIndicatorZone
        contentHeight: height
        // Displayed strip width drives both the scrollable extent and the
        // centering slot; at least the viewport width so the strip centers
        // when it fits.
        contentWidth: Math.max(width, viewportActionToolbar.width * viewportActionToolbar.scale)
        interactive: viewportActionToolbar.width * viewportActionToolbar.scale > width
        flickableDirection: Flickable.HorizontalFlick
        clip: true

        // W8 capture review (P0): persistent while the strip overflows
        // (AlwaysOn), styled from the theme's scrollbar tokens, and docked
        // into the reserved transparent band below the capsule — never over
        // the buttons.
        ScrollBar.horizontal: ScrollBar {
            id: stripScrollBar
            policy: toolbarFlick.interactive ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
            height: 4
            minimumSize: Math.min(1, 32 / Math.max(1, width))
            background: Rectangle {
                implicitHeight: 4
                radius: 2
                color: Theme.scrollBarTrackColor
            }
            contentItem: Rectangle {
                radius: 2
                color: stripScrollBar.pressed ? Theme.scrollBarHoverColor
                                              : Theme.scrollBarColor
            }
        }

        Rectangle {
            id: viewportActionToolbar
            objectName: "prepareActionToolbar"
            // GLCanvas3D::_check_and_update_toolbar_icon_scale fits the whole
            // row to the available canvas. Scale hit targets with the artwork.
            transformOrigin: Item.Top
            scale: width > 0
                   ? Math.min(1, Math.max(root.minToolbarScale,
                                          (root.width - 16 - root.rightOverlayWidth) / width))
                   : 1
            // Center the DISPLAYED strip inside the scrollable extent.
            // transformOrigin Item.Top scales around the item's horizontal
            // center, so the visual rect is x + W/2 ± W*scale/2: solving for
            // a centered visual rect gives x = (contentWidth - W) / 2 (the
            // scale term cancels; x itself may go negative, the visual rect
            // never leaves [0, contentWidth], so scrolling reaches every
            // button — the former scale-aware formula pinned the visual
            // right edge at (contentWidth + W) / 2 and pushed the last
            // buttons past the scrollable range).
            x: (toolbarFlick.contentWidth - width) / 2
            width: stripRow.implicitWidth + 16
            height: root.viewportToolbarHeight
            radius: Theme.radiusXL
            border.width: 1
            border.color: Theme.borderSubtle
            color: root.actionToolbarSurface

        RowLayout {
            id: stripRow
            anchors.centerIn: parent
            spacing: root.toolbarGap

            // U09 (G4): the fixed nine-button set of the upstream main
            // toolbar (GLCanvas3D.cpp:6862-6990; the item list ends at
            // :6990 with layersediting) with its dedicated per-button
            // SVG assets: add/addplate/orient/arrange, then a separator,
            // then more/fewer (instance +/-), splitobjects/splitvolumes,
            // layersediting. The BUILDGATE selection block (duplicate/
            // delete/copy/paste/mirror x3/center/repair/settings) is
            // trimmed -- all ten actions live on the object context
            // menus (PrepareContextMenus.qml:220/235/240/251/271-273/293/
            // 336) and PreparePage.qml:81 (Delete), matching upstream,
            // which does not put them on this toolbar.

            ActionToolButton {
                iconName: "toolbar_open.svg"
                objectName: "prepareAddModelButton"
                // Upstream tooltip composes the shortkey suffix
                // (GLCanvas3D.cpp:6871-6872).
                toolTipText: qsTr("Add") + " [Ctrl+I]"
                onClicked: root.addModelRequested()
            }

            ActionToolButton {
                iconName: "toolbar_add_plate.svg"
                toolTipText: root.editorVm && root.editorVm.canAddPlate
                             ? qsTr("Add plate")
                             : qsTr("Maximum plate count reached")
                enabled: root.editorVm && root.editorVm.canAddPlate
                onClicked: root.editorVm.addPlate()
            }

            ActionToolButton {
                id: orientButton
                iconName: "toolbar_orient.svg"
                // Upstream two-line tooltip (GLCanvas3D.cpp:6888-6889).
                toolTipText: qsTr("Auto orient all/selected objects") + " [Q]\n"
                             + qsTr("Auto orient all objects on current plate") + " [Shift+Q]"
                enabled: root.editorVm && root.editorVm.canArrangeObjects
                onClicked: orientMenu.popup(orientButton, 0, orientButton.height + 2)
            }

            ActionToolButton {
                id: arrangeButton
                iconName: "toolbar_arrange.svg"
                // Upstream two-line tooltip (GLCanvas3D.cpp:6905-6906).
                toolTipText: qsTr("Arrange all objects") + " [A]\n"
                             + qsTr("Arrange objects on selected plates") + " [Shift+A]"
                enabled: root.editorVm && root.editorVm.canArrangeObjects
                onClicked: arrangeMenu.popup(arrangeButton, 0, arrangeButton.height + 2)
            }

            ToolbarSeparator { vertical: true }

            ActionToolButton {
                iconName: "toolbar_instance_add.svg"
                toolTipText: root.editorVm && root.editorVm.hasSelection
                             ? qsTr("Add instance") + " [+]"
                             : qsTr("Select one or more objects")
                enabled: root.editorVm && root.editorVm.hasSelection
                onClicked: root.editorVm.addSelectedInstance()
            }

            ActionToolButton {
                iconName: "toolbar_instance_remove.svg"
                toolTipText: root.editorVm && root.editorVm.hasSelection
                             ? qsTr("Remove instance") + " [-]"
                             : qsTr("Select one or more objects")
                enabled: root.editorVm && root.editorVm.hasSelection
                onClicked: root.editorVm.removeSelectedInstance()
            }

            ActionToolButton {
                iconName: "toolbar_split_objects.svg"
                toolTipText: root.editorVm && root.editorVm.hasSelection
                             ? qsTr("Split to objects")
                             : qsTr("Select one or more objects")
                enabled: root.editorVm && root.editorVm.hasSelection
                onClicked: if (root.editorVm) root.editorVm.splitSelectedToObjects()
            }

            ActionToolButton {
                iconName: "toolbar_split_parts.svg"
                toolTipText: root.editorVm && root.editorVm.hasSelection
                             ? qsTr("Split to parts")
                             : qsTr("Select one or more objects")
                enabled: root.editorVm && root.editorVm.hasSelection
                onClicked: if (root.editorVm) root.editorVm.splitSelectedToParts()
            }

            // 2026-12-19 UI review (P1): the former main-toolbar
            // layersediting duplicate of the gizmo-row Variable layer height
            // button is consolidated onto the gizmo-row carrier below — it
            // had no active-state highlight while the editor was open, so the
            // two entries could disagree on which one was "on". Upstream
            // keeps layersediting on the main toolbar (GLCanvas3D.cpp:
            // 6970-6990), but its main and gizmo toolbars never render the
            // same tool twice; the Qt6 strip does now that the gizmo row
            // carries the real layer-height editor mode.

            // Upstream separator toolbar between the main toolbar and the
            // gizmo row (GLCanvas3D.cpp:6938-6984; the gizmo overlay x
            // starts at main_toolbar_width + separator_width).
            ToolbarSeparator { vertical: true }

            // Gizmo row: exactly the upstream selectable set, in EType order
            // (GLGizmosManager.hpp:74-99 + get_selectable_idxs). Svg and
            // Simplify are NOT selectable upstream (GLGizmoSVG.hpp:89 /
            // GLGizmoSimplify.hpp:34): Svg opens from the Add > SVG menu and
            // emboss-volume double-click (GLCanvas3D.cpp:4845-4880) and
            // Simplify from the object context menu (GUI_Factories.cpp:2105
            // -> GUI_ObjectList.cpp:6255) -- both carriers already exist in
            // PrepareContextMenus.qml. P3 (2026-10-15) registered FuzzySkin
            // (hpp:82): mode 20 routes to the per-object fuzzy_skin config
            // channel (EditorViewModel fuzzySkin* API, upstream
            // GLGizmoFuzzySkin.cpp:326-359). W8 review (2026-12-19) added the
            // PrepareFuzzySkinPanel — effective-mode read + the
            // disabled-state enable link + the shared brush radius; the
            // stroke half is live through the shared painter path
            // (PrepareViewportBridge routes mode 20 to activePaintKind 3,
            // MeshEditService writes fuzzy_skin_facets). Assembly (hpp:87)
            // and BrimEars (hpp:89) still have no Qt6 gizmo mode
            // (RhiViewport.h) -- registered gap, no fabricated buttons. The
            // former separate Text button duplicated the single upstream
            // GLGizmoEmboss; the former Qt6-only Hollow/FaceDetector/Drill
            // buttons are non-upstream (Hollow is commented out in the pin's
            // GLGizmosManager.hpp) and were removed on 2026-10-09 -- their
            // gizmo modes stay registered in RhiViewport pending an OWzx-only
            // product decision. The retired advanced-cut mode was folded back
            // into the single upstream-style Cut tool (groove + connector
            // pins ride GizmoCut) with mode 14 kept as a numeric placeholder.
            GizmoToolButton { toolId: GLViewport.GizmoMove; textTip: qsTr("Move") }
            GizmoToolButton { toolId: GLViewport.GizmoRotate; textTip: qsTr("Rotate") }
            GizmoToolButton { toolId: GLViewport.GizmoScale; textTip: qsTr("Scale") }
            GizmoToolButton { toolId: GLViewport.GizmoFlatten; textTip: qsTr("Place on face") }
            GizmoToolButton { toolId: GLViewport.GizmoCut; textTip: qsTr("Cut") }
            GizmoToolButton { toolId: GLViewport.GizmoMeshBoolean; textTip: qsTr("Mesh boolean") }
            GizmoToolButton { toolId: GLViewport.GizmoSupportPaint; textTip: qsTr("Support painting") }
            GizmoToolButton { toolId: GLViewport.GizmoSeamPaint; textTip: qsTr("Seam painting") }
            // Upstream EType order: Seam(7) -> FuzzySkin(8) -> MmSegmentation(9).
            // Upstream name GLGizmoFuzzySkin::on_get_name
            // (GLGizmoFuzzySkin.cpp:28) "Paint-on fuzzy skin".
            GizmoToolButton { toolId: GLViewport.GizmoFuzzySkin; textTip: qsTr("Paint-on fuzzy skin") }
            // B5-B: the painter family's texture-displacement entry (Paint
            // Kind 4; upstream GLGizmoTextureDisplacement).
            GizmoToolButton { toolId: GLViewport.GizmoTextureDisplacement; textTip: qsTr("Texture displacement") }
            GizmoToolButton { toolId: GLViewport.GizmoVariableLayerHeight; textTip: qsTr("Variable layer height") }
            GizmoToolButton { toolId: GLViewport.GizmoMmuSegmentation; textTip: qsTr("Multicolor painting") }
            GizmoToolButton { toolId: GLViewport.GizmoEmboss; textTip: qsTr("Emboss") }
            // AU-3: upstream BrimEars gizmo (GLGizmosManager EType::BrimEars)
            // registered in the strip after Emboss, matching upstream order.
            GizmoToolButton { toolId: GLViewport.GizmoBrimEars; textTip: qsTr("Brim ears") }
            GizmoToolButton { objectName: "prepareMeasureButton"; toolId: GLViewport.GizmoMeasure; textTip: qsTr("Measure") }
        }
        }
    }

    component ToolbarSeparator: Rectangle {
        property bool vertical: false
        Layout.preferredWidth: vertical ? 1 : 24
        Layout.preferredHeight: vertical ? 22 : 1
        color: Theme.borderStrong
    }

    component ActionToolButton: CxIconButton {
        property string iconName: ""

        cxStyle: CxIconButton.Style.Ghost
        bareBorder: true
        buttonSize: root.targetToolbarButtonSize
        // 2026-10-26 pixel audit: 28px on the 40px box (upstream strip
        // proportions); the outline family reads at this size.
        iconSize: 28
        iconSource: root.iconBase + iconName
    }

    component GizmoToolButton: CxIconButton {
        property int toolId: -1
        property string textTip: ""

        // TBLC-selected (2026-10-20): upstream marks the active gizmo by
        // swapping the icon to its accent state tile (GLGizmosManager.cpp
        // :1274 current -> tile 2, the native-accent sprite; the toolbar
        // background is shared and NO button capsule is drawn). The former
        // solid-accent CxIconButton capsule drowned the light-gray glyph
        // and read as an empty green block; the active tool now shows the
        // monochrome Orca-teal icon on the same transparent Ghost button.
        readonly property bool toolActive: Boolean(root.viewport3d)
                                           && root.viewport3d.gizmoMode === toolId
        cxStyle: CxIconButton.Style.Ghost
        bareBorder: true
        buttonSize: root.targetToolbarButtonSize
        iconSize: 28
        iconSource: root.iconForTool(toolId, toolActive)
        enabled: root.canUseGizmo(toolId)
        toolTipText: root.gizmoTip(textTip, toolId)
        onClicked: root.activateGizmo(toolId)
    }
}
