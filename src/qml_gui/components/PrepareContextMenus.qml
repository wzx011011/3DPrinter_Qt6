import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import OWzx

Item {
    id: root

    required property var editorVm
    // U08 (⑬): ConfigViewModel for per-slot filament preset labels in the
    // Change Filament submenu (upstream reads preset_bundle->filament_presets,
    // GUI_Factories.cpp:2282-2287). Optional: without it the submenu falls
    // back to the "Filament %n" naming.
    property var configVm: null

    // G-07: bumped whenever a context menu is about to show. Dynamic item
    // texts below reference this tick so their one-shot Q_INVOKABLE bindings
    // re-evaluate at every popup instead of keeping creation-time values.
    property int menuRefreshTick: 0
    // Context-dependent enable gates. contextActionAvailable() is a plain
    // Q_INVOKABLE reading the viewport/list context captured at popup time, so
    // a bare binding on it is evaluated once at creation (context still
    // empty -> permanently disabled). Routing it through this helper makes the
    // binding depend on menuRefreshTick, which every menu bumps in
    // onAboutToShow, so the gates are re-evaluated at each popup (same
    // contract as the G-07 texts / plate-menu gates).
    function ctxAvail(action) {
        void menuRefreshTick
        return !!editorVm && editorVm.contextActionAvailable(action)
    }

    // Shared by the object and multi-selection menus (GUI_Factories.cpp).
    component RepairAction: CxMenuItem {
        objectName: "repairModelAction"
        text: qsTr("修复模型")
        enabled: root.ctxAvail("repair") && !root.editorVm.meshRepairBusy
        onTriggered: root.editorVm.requestMeshRepair(false)
    }

    component AutoDropAction: CxMenuItem {
        checkable: true
        text: qsTr("Auto Drop")
        enabled: root.ctxAvail("drop")
        checked: {
            void root.menuRefreshTick
            return !!root.editorVm && !!root.editorVm.selectionAutoDrop
        }
        onTriggered: root.editorVm.toggleSelectionAutoDrop()
    }

    signal requestAddModels()
    // Add-primitive flow: the page shell checks
    // editorVm.primitiveSizeDialogEnabled() and either invokes the undoable
    // VM API with bed-scaled/saved defaults or opens PrimitiveSizeDialog
    // (upstream ObjectList::primitive_size, GUI_ObjectList.cpp:2543-2568).
    // volumeType < 0 = whole object on the context plate (upstream
    // ModelVolumeType::INVALID -> load_shape_object).
    signal requestAddPrimitive(int primitiveType, int volumeType)
    signal requestReplacePart()
    signal requestReplaceAll()
    signal requestExport(bool separateFiles, bool drcFormat)
    signal requestConfirmDelete()
    signal requestConfirmClearPlate()
    signal requestConfirmDeletePlate()
    signal requestActivateGizmo(int mode)
    // "添加标准模型 > SVG" on the bed / plate menus: pick a file, new object.
    signal requestAddSvgObject()
    signal requestObjectLayers()
    signal requestRenamePlate()
    signal requestObjectGridSelected()
    // X6: the shared object menu's Rename item (upstream
    // append_menu_item_rename first in create_common_object_menu,
    // GUI_Factories.cpp:1422 -> obj_list()->rename_item, GUI_ObjectList.cpp
    // :6080). PreparePage routes this to the object-list panel's inline
    // editor. The part menu's upstream Rename first item rides the same
    // signal once a renameVolume service surface exists (parity doc §7).
    signal requestRenameSelected()

    function addHandyModel(modelId) {
        if (root.editorVm)
            root.editorVm.addHandyModelToContextPlate(modelId)
    }

    // P16.4: Change Filament submenu family (upstream MenuFactory::
    // append_menu_item_change_filament, GUI_Factories.cpp:2209-2295).
    // U08 (⑬): items carry the slot's preset label with a "Filament %n"
    // fallback (:2282-2287). The "Default" row is only appended when the
    // selection contains a modifier volume (:2271-2278, loop start :2280).
    // Upstream keeps is_active_extruder constantly false (:2268-2269), so no
    // "(current)" suffix and no disabled row.
    component ChangeFilamentSubmenu: CxMenu {
        id: filamentMenu
        // Upstream labels the submenu "Change Filament" for a single
        // selection and "Set Filament for selected items" for multi
        // (:2266-2267, :2289).
        title: (root.editorVm && root.editorVm.selectedObjectCount > 1)
                   ? qsTr("Set Filament for selected items") : qsTr("Change Filament")
        enabled: root.ctxAvail("changeFilament")
        onAboutToShow: ++root.menuRefreshTick
        Instantiator {
            // index 0 = "Default" row, 1..N = the filament slots. C8: the
            // count is a Q_INVOKABLE (untracked), so tie it to the per-popup
            // refresh tick or the row count goes stale after adding/removing
            // filaments or loading a project.
            model: {
                void root.menuRefreshTick
                return root.configVm ? root.configVm.filamentSlotCount() + 1 : 1
            }
            delegate: CxMenuItem {
                id: filItem
                required property int index
                // G-07: re-evaluate per popup (Q_INVOKABLE reads are not
                // tracked by the QML engine).
                readonly property bool _isDefaultRow: index === 0
                readonly property bool _defaultRowAllowed: {
                    void root.menuRefreshTick
                    return !!root.editorVm && root.editorVm.selectionHasModifierVolume()
                }
                // Upstream row loop starts at i=0 ("Default") only when the
                // selection carries a modifier volume (GUI_Factories.cpp:2280).
                visible: !_isDefaultRow || _defaultRowAllowed
                readonly property string _presetLabel: {
                    void root.menuRefreshTick
                    if (_isDefaultRow)
                        return qsTr("Default")
                    if (root.configVm) {
                        // Row n is "Filament n"; filamentPresetForSlot is
                        // 0-based (slot 0 = filament 1, as in LeftSidebar). C8.
                        var preset = root.configVm.filamentPresetForSlot(index - 1)
                        if (preset && preset.length > 0)
                            return preset
                    }
                    return qsTr("Filament %1").arg(index)
                }
                // No "(current)" suffix and no per-row disable: upstream
                // is_active_extruder is constantly false (:2268-2269).
                text: _presetLabel
                onTriggered: if (root.editorVm) root.editorVm.setExtruderForSelectedItems(index)
            }
            onObjectAdded: (index, object) => filamentMenu.insertItem(index, object)
            onObjectRemoved: (index, object) => filamentMenu.removeItem(object)
        }
    }

    // P16.9: Flush Options submenu (upstream append_menu_items_flush_options,
    // GUI_Factories.cpp:1104-1196). U08 (③): real check items like upstream
    // append_menu_check_item; the check state stays Backend-owned
    // (flushOptionValue per popup via G-07 tick).
    component FlushOptionsSubmenu: CxMenu {
        title: qsTr("Flush Options")
        enabled: root.ctxAvail("flushOptions")
        onAboutToShow: ++root.menuRefreshTick
        CxMenuItem {
            checkable: true
            checked: {
                const tick = root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.flushOptionValue(0)
            }
            text: qsTr("Flush into objects' infill")
            onTriggered: if (root.editorVm) root.editorVm.toggleFlushOption(0)
        }
        CxMenuItem {
            checkable: true
            checked: {
                const tick = root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.flushOptionValue(1)
            }
            text: qsTr("Flush into this object")
            onTriggered: if (root.editorVm) root.editorVm.toggleFlushOption(1)
        }
        CxMenuItem {
            checkable: true
            checked: {
                const tick = root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.flushOptionValue(2)
            }
            text: qsTr("Flush into objects' support")
            onTriggered: if (root.editorVm) root.editorVm.toggleFlushOption(2)
        }
    }

    // U08 (⑨): Change Type submenu shared by the part/text/svg menus
    // (upstream append_menu_item_change_type, GUI_Factories.cpp:809-876):
    // title "Change Type" (:811), five check items reflecting the selected
    // volume type (:838-852), with Support Blocker/Enforcer disabled while
    // the selection holds a text or SVG volume (:854-871).
    component ChangeTypeSubmenu: CxMenu {
        id: typeMenu
        title: qsTr("Change Type")
        enabled: root.editorVm && root.editorVm.hasSelectedVolume
        onAboutToShow: ++root.menuRefreshTick
        CxMenuItem {
            checkable: true
            checked: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.getSelectedVolumeType() === 0
            }
            text: qsTr("Part")
            onTriggered: root.editorVm.changeVolumeType(0)
        }
        CxMenuItem {
            checkable: true
            checked: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.getSelectedVolumeType() === 1
            }
            text: qsTr("Negative Part")
            onTriggered: root.editorVm.changeVolumeType(1)
        }
        CxMenuItem {
            checkable: true
            checked: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.getSelectedVolumeType() === 2
            }
            text: qsTr("Modifier")
            onTriggered: root.editorVm.changeVolumeType(2)
        }
        CxMenuItem {
            checkable: true
            checked: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.getSelectedVolumeType() === 3
            }
            // Upstream disables Blocker/Enforcer while the selection carries
            // a text or SVG volume (GUI_Factories.cpp:854-871); emboss
            // identity tags are >=100 (TextEmboss/SvgEmboss) on the Qt6
            // baseline, engine values never reach them.
            enabled: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                var t = root.editorVm ? root.editorVm.getSelectedVolumeType() : -1
                return t >= 0 && t < 100
            }
            text: qsTr("Support Blocker")
            onTriggered: root.editorVm.changeVolumeType(3)
        }
        CxMenuItem {
            checkable: true
            checked: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.getSelectedVolumeType() === 4
            }
            enabled: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                var t = root.editorVm ? root.editorVm.getSelectedVolumeType() : -1
                return t >= 0 && t < 100
            }
            text: qsTr("Support Enforcer")
            onTriggered: root.editorVm.changeVolumeType(4)
        }
        // v2.5.3 Precise Seam (upstream Change Type tail entry,
        // GUI_Factories.cpp:921-925): single "Precise Seam" item mapping to
        // PRECISE_SEAM_CENTER with subtype preservation -- volumes that are
        // already Precise Seam keep LEFT/RIGHT/etc.; the checkbox matches
        // ANY of the six subtypes (:938-949).
        CxMenuItem {
            checkable: true
            checked: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                var t = root.editorVm ? root.editorVm.getSelectedVolumeType() : -1
                return t >= 5 && t <= 10
            }
            enabled: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                var t = root.editorVm ? root.editorVm.getSelectedVolumeType() : -1
                return t >= 0 && t < 100
            }
            text: qsTr("Precise Seam")
            onTriggered: root.editorVm.changeVolumeType(5)
        }
    }

    // v2.5.3 Precise Seam Type subtype picker (upstream
    // append_menu_item_precise_seam_submenu, GUI_Factories.cpp:1458-1582):
    // check items (never radio), one per subtype, ticked for every subtype
    // present in the selection; shown only while ALL selected volumes are
    // Precise Seam (a mixed PS/non-PS selection must unify through Change
    // Type first, :1477-1507). Handlers set the subtype VERBATIM
    // (preserve_ps_subtype=false, :1543-1549) so CENTER stays reachable.
    component PreciseSeamTypeSubmenu: CxMenu {
        id: psMenu
        title: qsTr("Precise Seam Type")
        enabled: {
            void root.menuRefreshTick
            if (!root.editorVm || !root.editorVm.hasSelectedVolume)
                return false
            var t = root.editorVm.getSelectedVolumeType()
            return t >= 5 && t <= 10
        }
        onAboutToShow: ++root.menuRefreshTick
        CxMenuItem {
            checkable: true
            checked: {
                void root.menuRefreshTick
                return !!root.editorVm && root.editorVm.getSelectedVolumeType() === 5
            }
            text: qsTr("Seam Center")
            onTriggered: root.editorVm.setVolumePreciseSeamSubtype(5)
        }
        CxMenuItem {
            checkable: true
            checked: {
                void root.menuRefreshTick
                return !!root.editorVm && root.editorVm.getSelectedVolumeType() === 6
            }
            text: qsTr("Seam Left")
            onTriggered: root.editorVm.setVolumePreciseSeamSubtype(6)
        }
        CxMenuItem {
            checkable: true
            checked: {
                void root.menuRefreshTick
                return !!root.editorVm && root.editorVm.getSelectedVolumeType() === 7
            }
            text: qsTr("Seam Right")
            onTriggered: root.editorVm.setVolumePreciseSeamSubtype(7)
        }
        CxMenuItem {
            checkable: true
            checked: {
                void root.menuRefreshTick
                return !!root.editorVm && root.editorVm.getSelectedVolumeType() === 8
            }
            text: qsTr("Seam Enforced")
            onTriggered: root.editorVm.setVolumePreciseSeamSubtype(8)
        }
        CxMenuItem {
            checkable: true
            checked: {
                void root.menuRefreshTick
                return !!root.editorVm && root.editorVm.getSelectedVolumeType() === 9
            }
            text: qsTr("Seam Blocked")
            onTriggered: root.editorVm.setVolumePreciseSeamSubtype(9)
        }
        CxMenuItem {
            checkable: true
            checked: {
                void root.menuRefreshTick
                return !!root.editorVm && root.editorVm.getSelectedVolumeType() === 10
            }
            text: qsTr("Seam Neutral")
            onTriggered: root.editorVm.setVolumePreciseSeamSubtype(10)
        }
    }

    // U08 (⑥): the four convert entries ride as FLAT items at the tail of
    // the object/part/multi menus (append_menu_items_convert_unit,
    // GUI_Factories.cpp:1197-1251; call sites :1853/:1875/:1959) instead of a
    // submenu. Upstream appends each entry only while the selection's volume
    // conversion state allows it; the Qt6 service exposes no per-volume
    // conversion state (ProjectService keeps none outside
    // convertObjectUnits), so all four stay listed.
    component ConvertUnitsItems: Repeater {
        model: [
            { name: qsTr("Convert from Inches"), conv: 1 },
            { name: qsTr("Restore to Inch"), conv: 0 },
            { name: qsTr("Convert from Meters"), conv: 3 },
            { name: qsTr("Restore to Meter"), conv: 2 }
        ]
        delegate: CxMenuItem {
            required property var modelData
            text: modelData.name
            enabled: root.ctxAvail("convertUnits")
            onTriggered: root.editorVm.convertSelectedObjectUnits(modelData.conv)
        }
    }

    // P16.5: per-type add-volume submenus (upstream ADD_VOLUME_MENU_ITEMS +
    // append_submenu_add_generic, GUI_Factories.cpp:338-345, :556-572).
    // Primitives land as the submenu's volume type. Text/SVG creation opens
    // the matching gizmo and is only whitelisted for the part/negative/
    // modifier types (append_menu_itemm_add_, :689-691).
    component AddVolumeTypeSubmenu: CxMenu {
        id: addVolMenu
        property int volumeType: 0
        title: volumeType === 0 ? qsTr("Add Part")
             : volumeType === 1 ? qsTr("Add Negative Part")
             : volumeType === 2 ? qsTr("Add Modifier")
             : volumeType === 3 ? qsTr("Add Support Blocker")
             : volumeType === 5 ? qsTr("Add Precise Seam")
             : qsTr("Add Support Enforcer")
        enabled: root.ctxAvail("addVolume")
        onAboutToShow: ++root.menuRefreshTick
        CxMenuItem {
            text: qsTr("Load...")
            onTriggered: addPartFileDialogComp.createObject(root, {
                volumeType: addVolMenu.volumeType
            }).open()
        }
        MenuSeparator { }
        // Upstream primitive order Cube/Cylinder/Sphere/Cone/Disc/Torus
        // (:556-572). All six map onto the canonical primitive enum shared by
        // ProjectService::addPrimitive and addPrimitiveToPlate
        // (OWzx::Primitives: 0=cube, 1=sphere, 2=cylinder, 3=cone, 4=torus,
        // 5=disc), so every entry builds the real upstream create_mesh
        // geometry.
        CxMenuItem { text: qsTr("Cube"); onTriggered: root.requestAddPrimitive(0, addVolMenu.volumeType) }
        CxMenuItem { text: qsTr("Cylinder"); onTriggered: root.requestAddPrimitive(2, addVolMenu.volumeType) }
        CxMenuItem { text: qsTr("Sphere"); onTriggered: root.requestAddPrimitive(1, addVolMenu.volumeType) }
        CxMenuItem { text: qsTr("Cone"); onTriggered: root.requestAddPrimitive(3, addVolMenu.volumeType) }
        CxMenuItem { text: qsTr("Disc"); onTriggered: root.requestAddPrimitive(5, addVolMenu.volumeType) }
        CxMenuItem { text: qsTr("Torus"); onTriggered: root.requestAddPrimitive(4, addVolMenu.volumeType) }
        MenuSeparator { visible: addVolMenu.volumeType <= 2 }
        CxMenuItem {
            // 2026-12-19 UI review (P0): upstream Add > Text opens the single
            // text gizmo (GLGizmoEmboss — GUI_Factories.cpp:689-697 appends
            // the Text row to every add-volume menu). The Qt6 menu used to
            // activate the retired Qt6-only GizmoText (mode 16), whose panel
            // is gone; the row now gates and opens the upstream Emboss
            // gizmo (mode 12) like the text menu's "Edit text" entry.
            visible: addVolMenu.volumeType <= 2
                     && !!root.editorVm
                     && (root.editorVm.availableGizmoMask & (1 << 12)) !== 0
            text: qsTr("Text")
            onTriggered: root.requestActivateGizmo(12)
        }
        CxMenuItem {
            visible: addVolMenu.volumeType <= 2
                     && !!root.editorVm
                     && (root.editorVm.availableGizmoMask & (1 << 17)) !== 0
            text: qsTr("SVG")
            onTriggered: root.requestActivateGizmo(17)
        }
    }

    // Canonical coordinate contract: (x, y) are window-scene coordinates
    // (mapped via mapToItem(null, ...) by viewport/tree callers). Map once
    // into root-local (= menu.parent-local) space before calling popup(px, py).
    function openResolved(family, x, y) {
        const p = root.mapFromItem(null, x, y)
        if (family === 0)
            defaultMenu.popup(p.x, p.y)
        else if (family === 1)
            objectMenu.popup(p.x, p.y)
        else if (family === 2)
            partMenu.popup(p.x, p.y)
        else if (family === 3)
            multiMenu.popup(p.x, p.y)
        else if (family === 4)
            plateMenu.popup(p.x, p.y)
        else if (family === 5)
            textMenu.popup(p.x, p.y)
        else if (family === 6)
            svgMenu.popup(p.x, p.y)
        // 5.2 batch 3: the three CanvasAssembleView families (upstream
        // Plater.cpp:14245-14256 routes by current_panel == assemble_view).
        else if (family === 7)
            assembleObjectMenu.popup(p.x, p.y)
        else if (family === 8)
            assemblePartMenu.popup(p.x, p.y)
        else if (family === 9)
            assembleMultiMenu.popup(p.x, p.y)
    }

    CxMenu {
        id: defaultMenu
        onAboutToShow: ++root.menuRefreshTick
        // Upstream create_default_menu Windows branch (GUI_Factories.cpp:
        // 1391-1417): Add Primitive ▸, Add Handy models ▸, Add Models, one
        // separator, then the Show Labels check item (:1413-1417).
        CxMenu {
            title: qsTr("Add Primitive")
            enabled: root.ctxAvail("addPrimitive")
            // INVALID-typed append_submenu_add_generic (:556-572): no
            // "Load..." row, six primitives in upstream order, then the
            // Text/SVG gizmo rows (:575-576 + :689-697 whitelist INVALID).
            CxMenuItem { text: qsTr("Cube"); onTriggered: root.requestAddPrimitive(0, -1) }
            CxMenuItem { text: qsTr("Cylinder"); onTriggered: root.requestAddPrimitive(2, -1) }
            CxMenuItem { text: qsTr("Sphere"); onTriggered: root.requestAddPrimitive(1, -1) }
            CxMenuItem { text: qsTr("Cone"); onTriggered: root.requestAddPrimitive(3, -1) }
            CxMenuItem { text: qsTr("Disc"); onTriggered: root.requestAddPrimitive(5, -1) }
            CxMenuItem { text: qsTr("Torus"); onTriggered: root.requestAddPrimitive(4, -1) }
            MenuSeparator { }
            // INVALID-typed Text / SVG (GUI_Factories.cpp:689-697): with no
            // object to attach to they create a new text / SVG object.
            CxMenuItem {
                text: qsTr("Text")
                onTriggered: root.editorVm.addTextObjectToContextPlate()
            }
            CxMenuItem {
                text: qsTr("SVG")
                onTriggered: root.requestAddSvgObject()
            }
        }
        CxMenu {
            title: qsTr("Add Handy models")
            CxMenuItem { text: qsTr("Orca Cube"); onTriggered: root.addHandyModel("orca-cube") }
            CxMenuItem { text: qsTr("OrcaSliced Combo"); onTriggered: root.addHandyModel("orca-sliced-combo") }
            CxMenuItem { text: qsTr("Orca Badge"); onTriggered: root.addHandyModel("orca-badge") }
            CxMenuItem { text: qsTr("Orca Tolerance Test"); onTriggered: root.addHandyModel("orca-tolerance-test") }
            CxMenuItem { text: qsTr("3DBenchy"); onTriggered: root.addHandyModel("3dbenchy") }
            CxMenuItem { text: qsTr("Cali Cat"); onTriggered: root.addHandyModel("cali-cat") }
            CxMenuItem { text: qsTr("Autodesk FDM Test"); onTriggered: root.addHandyModel("autodesk-fdm-test") }
            CxMenuItem { text: qsTr("Voron Cube"); onTriggered: root.addHandyModel("voron-cube") }
            CxMenuItem { text: qsTr("Stanford Bunny"); onTriggered: root.addHandyModel("stanford-bunny") }
            CxMenuItem { text: qsTr("Orca String Hell"); onTriggered: root.addHandyModel("orca-string-hell") }
        }
        // Upstream label "Add Models" without dots (:1400).
        CxMenuItem { text: qsTr("Add Models"); onTriggered: root.requestAddModels() }
        MenuSeparator { }
        // Upstream "Show Labels" is a check item
        // (append_menu_check_item, GUI_Factories.cpp:1415-1417), checked =
        // labels shown.
        CxMenuItem {
            checkable: true
            checked: !!root.editorVm && root.editorVm.showLabels
            text: qsTr("Show Labels")
            onTriggered: root.editorVm.showLabels = !root.editorVm.showLabels
        }
    }

    CxMenu {
        id: objectMenu
        onAboutToShow: ++root.menuRefreshTick
        // Upstream create_extra_object_menu (GUI_Factories.cpp:1463-1524)
        // plus the object_menu() dynamic tail (:1851-1860).
        // X6: Rename leads the object menu (create_common_object_menu calls
        // append_menu_item_rename FIRST, GUI_Factories.cpp:1420-1425); the
        // action opens the object-list panel's inline editor, matching
        // obj_list()->rename_item() editing the selected row.
        CxMenuItem {
            text: qsTr("Rename")
            enabled: root.editorVm && root.editorVm.selectedSourceObjectIndex >= 0
            onTriggered: root.requestRenameSelected()
        }
        // Instance manipulation group (append_menu_items_instance_manipulation,
        // :2018-2035); upstream labels carry the +/- shortcut annotations.
        CxMenuItem {
            text: qsTr("Add instance") + "\t+"
            enabled: root.ctxAvail("addInstance")
            onTriggered: root.editorVm.addSelectedInstance()
        }
        CxMenuItem {
            text: qsTr("Remove instance") + "\t-"
            enabled: root.ctxAvail("removeInstance")
            onTriggered: root.editorVm.removeSelectedInstance()
        }
        CxMenuItem {
            text: qsTr("Set number of instances...")
            enabled: root.ctxAvail("setInstances")
            onTriggered: instanceCountDialog.open()
        }
        CxMenuItem {
            text: qsTr("Fill bed with instances...")
            enabled: root.ctxAvail("fillBedInstances")
            onTriggered: root.editorVm.fillBedWithInstances()
        }
        MenuSeparator { }
        // Dynamic label: "Set as Individual Objects" for a single full-object
        // selection (append_menu_item_instance_to_object :878-898).
        CxMenuItem {
            text: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return (root.editorVm && root.editorVm.selectionIsSingleFullObject())
                           ? qsTr("Set as Individual Objects")
                           : qsTr("Set as An Individual Object")
            }
            enabled: root.ctxAvail("instanceToObject")
            onTriggered: root.editorVm.instanceToObject(-1)
        }
        MenuSeparator { }
        // Clone with the upstream Ctrl+K annotation (append_menu_item_clone,
        // :2084-2099). UI-review-helium P1: the chord renders the platform
        // glyph (⌘K) on macOS instead of the literal Ctrl+.
        CxMenuItem {
            text: qsTr("Clone") + "\t" + (Qt.platform.os === "osx" ? "⌘K" : "Ctrl+K")
            enabled: root.ctxAvail("duplicate")
            onTriggered: root.editorVm.requestCloneDialog()
        }
        CxMenuItem {
            text: qsTr("阵列...")
            enabled: root.ctxAvail("duplicate")
            onTriggered: root.requestObjectGridSelected()
        }
        CxMenuItem {
            objectName: "alignXMinAction"
            text: qsTr("对齐 X 左")
            enabled: !!root.editorVm && root.editorVm.canAlignSelection
            onTriggered: root.editorVm.alignSelected(0, 0, false)
        }
        CxMenuItem {
            text: qsTr("对齐 X 中心")
            enabled: !!root.editorVm && root.editorVm.canAlignSelection
            onTriggered: root.editorVm.alignSelected(0, 1, false)
        }
        CxMenuItem {
            text: qsTr("对齐 X 右")
            enabled: !!root.editorVm && root.editorVm.canAlignSelection
            onTriggered: root.editorVm.alignSelected(0, 2, false)
        }
        CxMenuItem {
            text: qsTr("对齐 Y 前")
            enabled: !!root.editorVm && root.editorVm.canAlignSelection
            onTriggered: root.editorVm.alignSelected(1, 0, false)
        }
        CxMenuItem {
            text: qsTr("对齐 Y 中心")
            enabled: !!root.editorVm && root.editorVm.canAlignSelection
            onTriggered: root.editorVm.alignSelected(1, 1, false)
        }
        CxMenuItem {
            text: qsTr("对齐 Y 后")
            enabled: !!root.editorVm && root.editorVm.canAlignSelection
            onTriggered: root.editorVm.alignSelected(1, 2, false)
        }
        CxMenuItem {
            text: qsTr("对齐 Z 底")
            enabled: !!root.editorVm && root.editorVm.canAlignSelection
            onTriggered: root.editorVm.alignSelected(2, 0, false)
        }
        CxMenuItem {
            text: qsTr("对齐 Z 中心")
            enabled: !!root.editorVm && root.editorVm.canAlignSelection
            onTriggered: root.editorVm.alignSelected(2, 1, false)
        }
        CxMenuItem {
            text: qsTr("对齐 Z 顶")
            enabled: !!root.editorVm && root.editorVm.canAlignSelection
            onTriggered: root.editorVm.alignSelected(2, 2, false)
        }
        CxMenuItem {
            objectName: "alignToParentXAction"
            text: qsTr("对齐到父件/平板 X 中心")
            enabled: !!root.editorVm && root.editorVm.canAlignSelectionToParent
            onTriggered: root.editorVm.alignSelected(0, 1, true)
        }
        CxMenuItem {
            objectName: "distributeXAction"
            text: qsTr("沿 X 等距分布")
            enabled: !!root.editorVm && root.editorVm.canDistributeSelection
            onTriggered: root.editorVm.distributeSelected(0)
        }
        CxMenuItem {
            text: qsTr("沿 Y 等距分布")
            enabled: !!root.editorVm && root.editorVm.canDistributeSelection
            onTriggered: root.editorVm.distributeSelected(1)
        }
        CxMenuItem {
            text: qsTr("沿 Z 等距分布")
            enabled: !!root.editorVm && root.editorVm.canDistributeSelection
            onTriggered: root.editorVm.distributeSelected(2)
        }
        // R1C-03: scale the selection to fit the print volume (upstream
        // "Scale selection to fit print volume", GUI_Factories.cpp:1279;
        // API existed orphaned).
        CxMenuItem {
            text: qsTr("缩放至打印体积")
            enabled: root.editorVm && root.editorVm.selectedObjectCount > 0
            onTriggered: root.editorVm.scaleSelectionToFitBed()
        }
        // Upstream "Fill bed with instances" (GUI_Factories.cpp:2031; the
        // D3 (5.2 batch 2): true upstream "Fill bed with copies" semantics
        // (GUI_Factories.cpp:991-998 -> Plater::fill_bed_with_copies ->
        // FillBedJob(false), FillBedJob.cpp:208-217): packs the plate's free
        // area with NEW distinct objects of the selected template (one
        // arrange run, undoable). The instances variant is the CloneDialog
        // Fill button (fillBedWithInstances).
        CxMenuItem {
            text: qsTr("用副本铺满打印板...")
            enabled: root.editorVm && root.editorVm.selectedObjectCount === 1
            onTriggered: root.editorVm.fillBedWithCopies()
        }
        // R1A-12: move the selected object to another plate (upstream
        // ObjectList "Extruder"-adjacent plate ops; API existed orphaned).
        CxMenu {
            title: qsTr("移动到盘")
            objectName: "prepareMoveToPlateMenu"
            enabled: {
                void root.menuRefreshTick
                if (!root.editorVm || root.editorVm.selectedObjectCount === 0)
                    return false
                for (let i = 0; i < root.editorVm.plateCount; ++i)
                    if (root.editorVm.canMoveSelectionToPlate(i))
                        return true
                return false
            }
            onAboutToShow: ++root.menuRefreshTick
            Instantiator {
                model: root.editorVm ? root.editorVm.plateCount : 0
                delegate: CxMenuItem {
                    id: plateItem
                    required property int index
                    objectName: "prepareMoveToPlate" + index
                    text: qsTr("盘 %1").arg(index + 1)
                    enabled: {
                        void root.menuRefreshTick
                        return root.editorVm && root.editorVm.canMoveSelectionToPlate(index)
                    }
                    onTriggered: if (root.editorVm)
                        root.editorVm.moveSelectedObjectToPlate(index)
                }
                onObjectAdded: (index, object) => moveToPlateMenu.insertItem(index, object)
                onObjectRemoved: (index, object) => moveToPlateMenu.removeItem(object)
            }
            id: moveToPlateMenu
        }
        // Fix Model / Simplify Model / Subdivision mesh (Lost color)
        // (:1473-1475; labels :963/:2103/:2111).
        RepairAction { }
        CxMenuItem {
            text: qsTr("Simplify Model")
            enabled: root.ctxAvail("simplify")
                     && (root.editorVm.availableGizmoMask & (1 << 9)) !== 0
            // 2026-12-19 UI review (P1): this entry fired
            // simplifyMeshSelected() directly — an immediate, undoable-but
            // unreviewed decimation — while the Simplify gizmo panel is a
            // three-stage preview flow (Phase 240 GIZ-06). Upstream opens
            // the simplify gizmo from the context menu too
            // (GUI_Factories.cpp:2105 -> GUI_ObjectList.cpp:6255), so every
            // carrier routes through requestActivateGizmo(GizmoSimplify)
            // and the user confirms face count and error in the panel.
            onTriggered: root.requestActivateGizmo(9)
        }
        CxMenuItem {
            text: qsTr("Subdivision mesh") + qsTr("(Lost color)")
            enabled: root.ctxAvail("subdivide")
            onTriggered: root.editorVm.subdivideSelectedMesh()
        }
        // append_menu_item_merge_parts_to_single_part opens with its own
        // separator (:1268-1274).
        MenuSeparator { }
        CxMenuItem {
            text: qsTr("Mesh boolean")
            enabled: root.ctxAvail("meshBoolean")
            onTriggered: root.editorVm.booleanExecute()
        }
        CxMenuItem {
            text: qsTr("Center")
            enabled: root.editorVm && root.editorVm.canTransformSelection
            onTriggered: root.editorVm.centerSelectedObjects()
        }
        CxMenuItem {
            text: qsTr("Drop")
            enabled: root.ctxAvail("drop")
            onTriggered: root.editorVm.dropSelectedObjectsToBed()
        }
        // Split submenu with the upstream "To Objects"/"To Parts" labels
        // (:1484-1503).
        CxMenu {
            title: qsTr("Split")
            enabled: root.ctxAvail("splitObjects") || root.ctxAvail("splitParts")
            CxMenuItem {
                text: qsTr("To Objects")
                enabled: root.ctxAvail("splitObjects")
                onTriggered: root.editorVm.splitSelectedToObjects()
            }
            CxMenuItem {
                text: qsTr("To Parts")
                enabled: root.ctxAvail("splitParts")
                onTriggered: root.editorVm.splitSelectedToParts()
            }
        }
        CxMenu {
            title: qsTr("Mirror")
            enabled: root.ctxAvail("mirror")
            CxMenuItem { text: qsTr("Along X Axis"); onTriggered: root.editorVm.mirrorSelectedObjects(0) }
            CxMenuItem { text: qsTr("Along Y Axis"); onTriggered: root.editorVm.mirrorSelectedObjects(1) }
            CxMenuItem { text: qsTr("Along Z Axis"); onTriggered: root.editorVm.mirrorSelectedObjects(2) }
        }
        // Upstream Delete carries the Del annotation on Windows
        // (append_menu_item_delete, :534-545).
        CxMenuItem {
            text: qsTr("Delete") + "\t" + qsTr("Del")
            enabled: root.ctxAvail("delete")
            onTriggered: root.requestConfirmDelete()
        }
        MenuSeparator { }
        // Five add-volume submenus plus the Height Range Modifier entry
        // (append_menu_items_add_volume :708-729 + layers_editing :731-739).
        // v2.5.3: the Add Precise Seam entry (upstream shows only the CENTER
        // row; subtypes 6..10 exist for tree icons/Change Type only,
        // :403-406/:790-793).
        AddVolumeTypeSubmenu { volumeType: 0 }
        AddVolumeTypeSubmenu { volumeType: 1 }
        AddVolumeTypeSubmenu { volumeType: 2 }
        AddVolumeTypeSubmenu { volumeType: 3 }
        AddVolumeTypeSubmenu { volumeType: 4 }
        AddVolumeTypeSubmenu { volumeType: 5 }
        CxMenuItem {
            text: qsTr("Height Range Modifier")
            enabled: root.ctxAvail("settings")
            onTriggered: root.requestObjectLayers()
        }
        MenuSeparator { }
        // Printable check item with the V annotation
        // (append_menu_item_printable :914-934, called :1514).
        CxMenuItem {
            checkable: true
            checked: {
                const tick = root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.objectPrintable(root.editorVm.selectedObjectIndex)
            }
            text: qsTr("Printable") + "\tV"
            enabled: root.ctxAvail("printable")
            onTriggered: root.editorVm.setSelectedObjectsPrintable(
                             !root.editorVm.objectPrintable(root.editorVm.selectedObjectIndex))
        }
        MenuSeparator { }
        AutoDropAction { objectName: "objectAutoDropAction" }
        MenuSeparator { }
        // Edit Process Settings + Copy/Paste Process Settings
        // (append_menu_item_per_object_process :2149-2187, called :1521).
        CxMenuItem {
            text: qsTr("Edit Process Settings")
            enabled: root.ctxAvail("settings")
            onTriggered: root.editorVm.requestSelectionSettings()
        }
        CxMenuItem {
            text: qsTr("Copy process settings")
            enabled: root.ctxAvail("copyProcessSettings")
            onTriggered: root.editorVm.copyContextProcessSettings()
        }
        CxMenuItem {
            text: qsTr("Paste process settings")
            enabled: root.ctxAvail("pasteProcessSettings")
            onTriggered: root.editorVm.pasteContextProcessSettings()
        }
        CxMenuItem {
            text: qsTr("Edit in Parameter Table")
            enabled: root.ctxAvail("settings")
            onTriggered: root.editorVm.requestSelectionSettings()
        }
        MenuSeparator { }
        CxMenuItem {
            text: qsTr("Reload from disk")
            enabled: root.ctxAvail("reload")
            onTriggered: root.editorVm.reloadSelectedFromDisk()
        }
        CxMenuItem {
            text: qsTr("Vibe 3D")
            enabled: root.ctxAvail("vibe3D")
            onTriggered: Backend.vibe3D.open()
        }
        // Replace 3D file... / Replace all with 3D files... (:1527-1528).
        CxMenuItem {
            text: qsTr("Replace 3D file...")
            enabled: root.ctxAvail("replaceWithStl")
            onTriggered: root.requestReplacePart()
        }
        CxMenuItem {
            text: qsTr("Replace all with 3D files...")
            enabled: root.ctxAvail("replaceWithStl")
            onTriggered: root.requestReplaceAll()
        }
        CxMenuItem {
            text: qsTr("Export as one STL...")
            enabled: root.ctxAvail("export")
            onTriggered: root.requestExport(false, false)
        }
        CxMenuItem {
            text: qsTr("Export as one DRC...")
            enabled: root.ctxAvail("export")
            onTriggered: root.requestExport(false, true)
        }
        // object_menu() dynamic tail (:1851-1860): convert entries, Flush
        // Options, Invalidate cut info, then Change Filament. The Edit
        // text/Edit SVG entries (:1856-1857) stay conditional on a text/SVG
        // volume selection upstream; the Qt6 menu family routes those
        // selections to textMenu/svgMenu, which carry them.
        ConvertUnitsItems { }
        FlushOptionsSubmenu { }
        CxMenuItem {
            text: qsTr("Invalidate cut info")
            enabled: root.ctxAvail("invalidateCutInfo")
            onTriggered: root.editorVm.invalidateSelectedCutInfo()
        }
        ChangeFilamentSubmenu { }
    }

    CxMenu {
        id: partMenu
        onAboutToShow: ++root.menuRefreshTick
        // Upstream create_bbl_part_menu (GUI_Factories.cpp:1611-1643) plus
        // the part_menu() tail (:1873-1879): convert entries, Change Filament,
        // and "Edit in Parameter Table" re-mounted last. The conditional
        // "Edit text" entry (:1614) is skipped: text volumes reach textMenu
        // in the Qt6 menu family.
        CxMenuItem {
            text: qsTr("Delete") + "\t" + qsTr("Del")
            enabled: root.ctxAvail("delete")
            onTriggered: root.requestConfirmDelete()
        }
        RepairAction { }
        CxMenuItem {
            text: qsTr("Simplify Model")
            enabled: root.ctxAvail("simplify")
                     && (root.editorVm.availableGizmoMask & (1 << 9)) !== 0
            // 2026-12-19 UI review (P1): this entry fired
            // simplifyMeshSelected() directly — an immediate, undoable-but
            // unreviewed decimation — while the Simplify gizmo panel is a
            // three-stage preview flow (Phase 240 GIZ-06). Upstream opens
            // the simplify gizmo from the context menu too
            // (GUI_Factories.cpp:2105 -> GUI_ObjectList.cpp:6255), so every
            // carrier routes through requestActivateGizmo(GizmoSimplify)
            // and the user confirms face count and error in the panel.
            onTriggered: root.requestActivateGizmo(9)
        }
        CxMenuItem {
            text: qsTr("Subdivision mesh") + qsTr("(Lost color)")
            enabled: root.ctxAvail("subdivide")
            onTriggered: root.editorVm.subdivideSelectedMesh()
        }
        CxMenuItem {
            text: qsTr("Center")
            enabled: root.editorVm && root.editorVm.canTransformSelection
            onTriggered: root.editorVm.centerSelectedObjects()
        }
        CxMenuItem {
            text: qsTr("Drop")
            enabled: root.ctxAvail("drop")
            onTriggered: root.editorVm.dropSelectedObjectsToBed()
        }
        CxMenu {
            title: qsTr("Mirror")
            enabled: root.ctxAvail("mirror")
            CxMenuItem { text: qsTr("Along X Axis"); onTriggered: root.editorVm.mirrorSelectedObjects(0) }
            CxMenuItem { text: qsTr("Along Y Axis"); onTriggered: root.editorVm.mirrorSelectedObjects(1) }
            CxMenuItem { text: qsTr("Along Z Axis"); onTriggered: root.editorVm.mirrorSelectedObjects(2) }
        }
        // Q9: the ObjectList::merge(false) entry -- merges every part of ONE
        // object into a single mesh object (Backend mergeSelectedPartsToSingle-
        // Object, P16.2 = GUI_ObjectList.cpp:3183-3194, shipped with undo +
        // selection tail but zero menu edges until now). Label/tooltip/gate are
        // the upstream menu item for merge(false): append_menu_item_merge_to_
        // single_object "Assemble" / "Assemble the selected objects into an
        // object with single part" (GUI_Factories.cpp:1260-1266), enabled by
        // can_merge_to_single_object (GUI_ObjectList.cpp:3585-3591) = the
        // selected object is multipart -- the Qt6 "mergeToSingle" gate
        // (EditorViewModel.cpp contextActionAvailable). Sits in the part menu
        // between Mirror and Split like upstream create_part_menu's
        // merge-parts item (GUI_Factories.cpp:1562-1568).
        CxMenuItem {
            text: qsTr("Assemble")
            enabled: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.contextActionAvailable("mergeToSingle")
            }
            HoverHandler { id: assemblePartsHover }
            ToolTip.visible: assemblePartsHover.hovered
            ToolTip.delay: 400
            ToolTip.text: qsTr("Assemble the selected objects into an object with single part")
            onTriggered: if (root.editorVm) root.editorVm.mergeSelectedPartsToSingleObject()
        }
        // X3: the full upstream "Mesh boolean" item registration
        // (append_menu_item_merge_parts_to_single_part, GUI_Factories.cpp:
        // 1268-1274, called from create_part_menu at :1563): label + tooltip
        // verbatim, gated by can_mesh_boolean (GUI_ObjectList.cpp:3595-3603)
        // via the "meshBooleanCombine" action, and backed by the real CSG
        // combine (ObjectList::boolean -> combine_mesh_fff, ported as
        // EditorViewModel::booleanCombineSelectedParts ->
        // ProjectService::booleanCombineObjectVolumes).
        CxMenuItem {
            text: qsTr("Mesh boolean")
            enabled: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.contextActionAvailable("meshBooleanCombine")
            }
            HoverHandler { id: meshBooleanHover }
            ToolTip.visible: meshBooleanHover.hovered
            ToolTip.delay: 400
            ToolTip.text: qsTr("Mesh boolean operations including union and subtraction")
            onTriggered: if (root.editorVm) root.editorVm.booleanCombineSelectedParts()
        }
        CxMenu {
            title: qsTr("Split")
            enabled: root.ctxAvail("splitObjects") || root.ctxAvail("splitParts")
            CxMenuItem {
                text: qsTr("To Objects")
                enabled: root.ctxAvail("splitObjects")
                onTriggered: root.editorVm.splitSelectedToObjects()
            }
            CxMenuItem {
                text: qsTr("To Parts")
                enabled: root.ctxAvail("splitParts")
                onTriggered: root.editorVm.splitSelectedToParts()
            }
        }
        MenuSeparator { }
        CxMenuItem {
            text: qsTr("Edit Process Settings")
            enabled: root.ctxAvail("settings")
            onTriggered: root.editorVm.requestSelectionSettings()
        }
        CxMenuItem {
            text: qsTr("Copy process settings")
            enabled: root.ctxAvail("copyProcessSettings")
            onTriggered: root.editorVm.copyContextProcessSettings()
        }
        CxMenuItem {
            text: qsTr("Paste process settings")
            enabled: root.ctxAvail("pasteProcessSettings")
            onTriggered: root.editorVm.pasteContextProcessSettings()
        }
        ChangeTypeSubmenu { }
        // v2.5.3: the subtype picker rides right after Change Type
        // (append_menu_item_precise_seam_submenu, GUI_Factories.cpp:2173/
        // :2286); it gates itself to all-Precise-Seam selections.
        PreciseSeamTypeSubmenu { }
        CxMenuItem {
            text: qsTr("Reload from disk")
            enabled: root.ctxAvail("reload")
            onTriggered: root.editorVm.reloadSelectedFromDisk()
        }
        CxMenuItem {
            text: qsTr("Vibe 3D")
            enabled: root.ctxAvail("vibe3D")
            onTriggered: Backend.vibe3D.open()
        }
        // Upstream label "Replace 3D file..." (append_menu_item_replace_with_stl,
        // :1019-1024, called :1641), same as the object menu.
        CxMenuItem {
            text: qsTr("Replace 3D file...")
            enabled: root.ctxAvail("replacePart")
            onTriggered: root.requestReplacePart()
        }
        CxMenuItem {
            text: qsTr("Replace all with 3D files...")
            enabled: root.ctxAvail("replaceWithStl")
            onTriggered: root.requestReplaceAll()
        }
        // part_menu() tail (:1873-1879).
        ConvertUnitsItems { }
        ChangeFilamentSubmenu { }
        CxMenuItem {
            text: qsTr("Edit in Parameter Table")
            enabled: root.editorVm && root.editorVm.canOpenSelectionSettings
            onTriggered: root.editorVm.requestSelectionSettings()
        }
    }

    CxMenu {
        id: textMenu
        onAboutToShow: ++root.menuRefreshTick
        // Upstream create_text_part_menu (GUI_Factories.cpp:1580-1594) plus
        // the text_part_menu() tail (:1880-1885): Change Filament then
        // "Edit in Parameter Table" re-mounted last.
        CxMenuItem {
            text: qsTr("Edit text")
            enabled: root.ctxAvail("textEdit")
                     && (root.editorVm.availableGizmoMask & (1 << 12)) !== 0
            onTriggered: root.requestActivateGizmo(12)
        }
        CxMenuItem {
            text: qsTr("Delete") + "\t" + qsTr("Del")
            enabled: root.ctxAvail("delete")
            onTriggered: root.requestConfirmDelete()
        }
        RepairAction { }
        CxMenuItem {
            text: qsTr("Simplify Model")
            enabled: root.ctxAvail("simplify")
                     && (root.editorVm.availableGizmoMask & (1 << 9)) !== 0
            // 2026-12-19 UI review (P1): this entry fired
            // simplifyMeshSelected() directly — an immediate, undoable-but
            // unreviewed decimation — while the Simplify gizmo panel is a
            // three-stage preview flow (Phase 240 GIZ-06). Upstream opens
            // the simplify gizmo from the context menu too
            // (GUI_Factories.cpp:2105 -> GUI_ObjectList.cpp:6255), so every
            // carrier routes through requestActivateGizmo(GizmoSimplify)
            // and the user confirms face count and error in the panel.
            onTriggered: root.requestActivateGizmo(9)
        }
        CxMenuItem {
            text: qsTr("Center")
            enabled: root.editorVm && root.editorVm.canTransformSelection
            onTriggered: root.editorVm.centerSelectedObjects()
        }
        CxMenu {
            title: qsTr("Mirror")
            enabled: root.ctxAvail("mirror")
            CxMenuItem { text: qsTr("Along X Axis"); onTriggered: root.editorVm.mirrorSelectedObjects(0) }
            CxMenuItem { text: qsTr("Along Y Axis"); onTriggered: root.editorVm.mirrorSelectedObjects(1) }
            CxMenuItem { text: qsTr("Along Z Axis"); onTriggered: root.editorVm.mirrorSelectedObjects(2) }
        }
        MenuSeparator { }
        CxMenuItem {
            text: qsTr("Edit Process Settings")
            enabled: root.ctxAvail("settings")
            onTriggered: root.editorVm.requestSelectionSettings()
        }
        CxMenuItem {
            text: qsTr("Copy process settings")
            enabled: root.ctxAvail("copyProcessSettings")
            onTriggered: root.editorVm.copyContextProcessSettings()
        }
        CxMenuItem {
            text: qsTr("Paste process settings")
            enabled: root.ctxAvail("pasteProcessSettings")
            onTriggered: root.editorVm.pasteContextProcessSettings()
        }
        ChangeTypeSubmenu { }
        // v2.5.3: the subtype picker rides right after Change Type
        // (append_menu_item_precise_seam_submenu, GUI_Factories.cpp:2173/
        // :2286); it gates itself to all-Precise-Seam selections.
        PreciseSeamTypeSubmenu { }
        ChangeFilamentSubmenu { }
        CxMenuItem {
            text: qsTr("Edit in Parameter Table")
            enabled: root.ctxAvail("settings")
            onTriggered: root.editorVm.requestSelectionSettings()
        }
    }

    CxMenu {
        id: svgMenu
        onAboutToShow: ++root.menuRefreshTick
        // Upstream create_svg_part_menu (GUI_Factories.cpp:1596-1609) plus
        // the svg_part_menu() tail (:1887-1893). No Center entry (unlike the
        // text menu, :1588 has it but the SVG menu does not).
        CxMenuItem {
            text: qsTr("Edit SVG")
            enabled: root.ctxAvail("svgEdit")
                     && (root.editorVm.availableGizmoMask & (1 << 17)) !== 0
            onTriggered: root.requestActivateGizmo(17)
        }
        CxMenuItem {
            text: qsTr("Delete") + "\t" + qsTr("Del")
            enabled: root.ctxAvail("delete")
            onTriggered: root.requestConfirmDelete()
        }
        RepairAction { }
        CxMenuItem {
            text: qsTr("Simplify Model")
            enabled: root.ctxAvail("simplify")
                     && (root.editorVm.availableGizmoMask & (1 << 9)) !== 0
            // 2026-12-19 UI review (P1): this entry fired
            // simplifyMeshSelected() directly — an immediate, undoable-but
            // unreviewed decimation — while the Simplify gizmo panel is a
            // three-stage preview flow (Phase 240 GIZ-06). Upstream opens
            // the simplify gizmo from the context menu too
            // (GUI_Factories.cpp:2105 -> GUI_ObjectList.cpp:6255), so every
            // carrier routes through requestActivateGizmo(GizmoSimplify)
            // and the user confirms face count and error in the panel.
            onTriggered: root.requestActivateGizmo(9)
        }
        CxMenu {
            title: qsTr("Mirror")
            enabled: root.ctxAvail("mirror")
            CxMenuItem { text: qsTr("Along X Axis"); onTriggered: root.editorVm.mirrorSelectedObjects(0) }
            CxMenuItem { text: qsTr("Along Y Axis"); onTriggered: root.editorVm.mirrorSelectedObjects(1) }
            CxMenuItem { text: qsTr("Along Z Axis"); onTriggered: root.editorVm.mirrorSelectedObjects(2) }
        }
        MenuSeparator { }
        CxMenuItem {
            text: qsTr("Edit Process Settings")
            enabled: root.ctxAvail("settings")
            onTriggered: root.editorVm.requestSelectionSettings()
        }
        CxMenuItem {
            text: qsTr("Copy process settings")
            enabled: root.ctxAvail("copyProcessSettings")
            onTriggered: root.editorVm.copyContextProcessSettings()
        }
        CxMenuItem {
            text: qsTr("Paste process settings")
            enabled: root.ctxAvail("pasteProcessSettings")
            onTriggered: root.editorVm.pasteContextProcessSettings()
        }
        ChangeTypeSubmenu { }
        // v2.5.3: the subtype picker rides right after Change Type
        // (append_menu_item_precise_seam_submenu, GUI_Factories.cpp:2173/
        // :2286); it gates itself to all-Precise-Seam selections.
        PreciseSeamTypeSubmenu { }
        ChangeFilamentSubmenu { }
        CxMenuItem {
            text: qsTr("Edit in Parameter Table")
            enabled: root.ctxAvail("settings")
            onTriggered: root.editorVm.requestSelectionSettings()
        }
    }

    CxMenu {
        id: multiMenu
        onAboutToShow: ++root.menuRefreshTick
        // Upstream multi_selection_menu normal multi-object branch
        // (GUI_Factories.cpp:1937-1966). The Qt6 family dispatch makes this
        // the only reachable multi branch: single volume selections resolve
        // to part/text/svg families and the all-plates branch needs a
        // multi-plate context the Qt6 viewport does not produce.
        CxMenuItem {
            text: qsTr("Assemble")
            enabled: root.editorVm && root.editorVm.canDuplicateSelectedObjects
            onTriggered: root.editorVm.assembleSelectedObjects()
        }
        CxMenuItem {
            text: qsTr("Center")
            enabled: root.editorVm && root.editorVm.canTransformSelection
            onTriggered: root.editorVm.centerSelectedObjects()
        }
        CxMenuItem {
            text: qsTr("Drop")
            enabled: root.ctxAvail("drop")
            onTriggered: root.editorVm.dropSelectedObjectsToBed()
        }
        // Upstream multi_selection_menu includes align/distribute items
        // (GUI_Factories.cpp:2245, :2271).
        CxMenuItem { text: qsTr("对齐 X 左"); enabled: !!root.editorVm && root.editorVm.canAlignSelection; onTriggered: root.editorVm.alignSelected(0, 0, false) }
        CxMenuItem { text: qsTr("对齐 X 中心"); enabled: !!root.editorVm && root.editorVm.canAlignSelection; onTriggered: root.editorVm.alignSelected(0, 1, false) }
        CxMenuItem { text: qsTr("对齐 X 右"); enabled: !!root.editorVm && root.editorVm.canAlignSelection; onTriggered: root.editorVm.alignSelected(0, 2, false) }
        CxMenuItem { text: qsTr("对齐 Y 前"); enabled: !!root.editorVm && root.editorVm.canAlignSelection; onTriggered: root.editorVm.alignSelected(1, 0, false) }
        CxMenuItem { text: qsTr("对齐 Y 中心"); enabled: !!root.editorVm && root.editorVm.canAlignSelection; onTriggered: root.editorVm.alignSelected(1, 1, false) }
        CxMenuItem { text: qsTr("对齐 Y 后"); enabled: !!root.editorVm && root.editorVm.canAlignSelection; onTriggered: root.editorVm.alignSelected(1, 2, false) }
        CxMenuItem { text: qsTr("对齐 Z 底"); enabled: !!root.editorVm && root.editorVm.canAlignSelection; onTriggered: root.editorVm.alignSelected(2, 0, false) }
        CxMenuItem { text: qsTr("对齐 Z 中心"); enabled: !!root.editorVm && root.editorVm.canAlignSelection; onTriggered: root.editorVm.alignSelected(2, 1, false) }
        CxMenuItem { text: qsTr("对齐 Z 顶"); enabled: !!root.editorVm && root.editorVm.canAlignSelection; onTriggered: root.editorVm.alignSelected(2, 2, false) }
        CxMenuItem { text: qsTr("对齐到父件/平板 X 中心"); enabled: !!root.editorVm && root.editorVm.canAlignSelectionToParent; onTriggered: root.editorVm.alignSelected(0, 1, true) }
        CxMenuItem { text: qsTr("沿 X 等距分布"); enabled: !!root.editorVm && root.editorVm.canDistributeSelection; onTriggered: root.editorVm.distributeSelected(0) }
        CxMenuItem { text: qsTr("沿 Y 等距分布"); enabled: !!root.editorVm && root.editorVm.canDistributeSelection; onTriggered: root.editorVm.distributeSelected(1) }
        CxMenuItem { text: qsTr("沿 Z 等距分布"); enabled: !!root.editorVm && root.editorVm.canDistributeSelection; onTriggered: root.editorVm.distributeSelected(2) }
        RepairAction { }
        CxMenuItem {
            text: qsTr("Delete") + "\t" + qsTr("Del")
            enabled: root.ctxAvail("delete")
            onTriggered: root.requestConfirmDelete()
        }
        MenuSeparator { }
        CxMenuItem {
            checkable: true
            checked: {
                const tick = root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.objectPrintable(root.editorVm.selectedObjectIndex)
            }
            text: qsTr("Printable") + "\tV"
            enabled: root.ctxAvail("printable")
            onTriggered: root.editorVm.setSelectedObjectsPrintable(
                             !root.editorVm.objectPrintable(root.editorVm.selectedObjectIndex))
        }
        MenuSeparator { }
        AutoDropAction { objectName: "multiAutoDropAction" }
        MenuSeparator { }
        CxMenuItem {
            text: qsTr("Edit Process Settings")
            enabled: root.ctxAvail("settings")
            onTriggered: root.editorVm.requestSelectionSettings()
        }
        CxMenuItem {
            text: qsTr("Copy process settings")
            enabled: root.ctxAvail("copyProcessSettings")
            onTriggered: root.editorVm.copyContextProcessSettings()
        }
        CxMenuItem {
            text: qsTr("Paste process settings")
            enabled: root.ctxAvail("pasteProcessSettings")
            onTriggered: root.editorVm.pasteContextProcessSettings()
        }
        MenuSeparator { }
        ConvertUnitsItems { }
        CxMenuItem {
            text: qsTr("Replace all with 3D files...")
            enabled: root.ctxAvail("replaceWithStl")
            onTriggered: root.requestReplaceAll()
        }
        ChangeFilamentSubmenu { }
        MenuSeparator { }
        CxMenuItem {
            text: qsTr("Export as one STL...")
            enabled: root.ctxAvail("export")
            onTriggered: root.requestExport(false, false)
        }
        CxMenuItem {
            text: qsTr("Export as STLs...")
            enabled: root.ctxAvail("export")
            onTriggered: root.requestExport(true, false)
        }
        CxMenuItem {
            text: qsTr("Export as one DRC...")
            enabled: root.ctxAvail("export")
            onTriggered: root.requestExport(false, true)
        }
        CxMenuItem {
            text: qsTr("Export as DRCs...")
            enabled: root.ctxAvail("export")
            onTriggered: root.requestExport(true, true)
        }
    }

    // ── 5.2 batch 3: the three CanvasAssembleView menus ──────────────────────
    // Upstream assemble_object_menu / assemble_part_menu /
    // assemble_multi_selection_menu (GUI_Factories.cpp:2283-2374): each
    // carries exactly Hide/Show + Delete + Change Filament (the PS-menu
    // extras are commented out in the pin). Hide/Show mirrors
    // append_menu_item_set_visible (:571-581): the label is "Hide" when ANY
    // selected volume is visible, and the action calls
    // setSelectedAssembleVisible(!hasShown) -- pure render state, no
    // Model/printable write, no undo command (D2).

    component AssembleSetVisibleItem: CxMenuItem {
        // G-07: the label re-evaluates per popup via menuRefreshTick
        // (Q_INVOKABLE reads are not tracked by the QML engine).
        text: {
            void root.menuRefreshTick
            return (root.editorVm && root.editorVm.assembleSelectionHasShown())
                ? qsTr("隐藏") : qsTr("显示")
        }
        onTriggered: if (root.editorVm)
            root.editorVm.setSelectedAssembleVisible(!root.editorVm.assembleSelectionHasShown())
    }

    component AssembleDeleteItem: CxMenuItem {
        text: qsTr("删除")
        enabled: root.ctxAvail("delete")
        onTriggered: root.requestConfirmDelete()
    }

    CxMenu {
        id: assembleObjectMenu
        onAboutToShow: ++root.menuRefreshTick
        AssembleSetVisibleItem { }
        MenuSeparator { }
        AssembleDeleteItem { }
        MenuSeparator { }
        ChangeFilamentSubmenu { }
    }

    CxMenu {
        id: assemblePartMenu
        onAboutToShow: ++root.menuRefreshTick
        AssembleSetVisibleItem { }
        MenuSeparator { }
        AssembleDeleteItem { }
        MenuSeparator { }
        ChangeFilamentSubmenu { }
    }

    CxMenu {
        id: assembleMultiMenu
        onAboutToShow: ++root.menuRefreshTick
        AssembleSetVisibleItem { }
        MenuSeparator { }
        AssembleDeleteItem { }
        MenuSeparator { }
        ChangeFilamentSubmenu { }
    }

    // The per-plate check is invokable, so it has no QML change signal.
    // Refresh only this action while the popup is visible.
    Connections {
        target: plateMenu.visible ? root.editorVm : null
        function onSliceReadinessChanged() { ++plateMenu.exportRevision }
    }
    CxMenu {
        id: plateMenu
        property int exportRevision: 0
        onAboutToShow: ++root.menuRefreshTick
        // Upstream create_plate_menu (GUI_Factories.cpp:1707-1813) plus the
        // plate_menu() tail (:2043-2048): Unlock/Lock and Edit Plate Name.
        CxMenuItem {
            text: qsTr("Select All")
            enabled: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.contextActionAvailable("plateSelect")
            }
            onTriggered: root.editorVm.selectAllOnPlate(root.editorVm.contextPlateIndex)
        }
        CxMenuItem {
            text: qsTr("Select All Plates")
            enabled: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.contextActionAvailable("plateSelectAllPlates")
            }
            onTriggered: root.editorVm.selectAllVisibleObjects()
        }
        CxMenuItem {
            text: qsTr("Delete All")
            enabled: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.contextActionAvailable("plateClear")
            }
            onTriggered: root.requestConfirmClearPlate()
        }
        CxMenuItem {
            text: qsTr("Arrange")
            enabled: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.contextActionAvailable("plateArrange")
            }
            onTriggered: root.editorVm.arrangePlate(root.editorVm.contextPlateIndex)
        }
        CxMenuItem {
            text: qsTr("Reload All")
            enabled: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.contextActionAvailable("plateReload")
            }
            onTriggered: root.editorVm.reloadAllOnPlate(root.editorVm.contextPlateIndex)
        }
        CxMenuItem {
            text: qsTr("Auto Rotate")
            enabled: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.contextActionAvailable("plateOrient")
            }
            onTriggered: root.editorVm.autoOrientContextPlate()
        }
        CxMenuItem {
            text: qsTr("Delete Plate")
            enabled: {
                void root.menuRefreshTick  // G-07: re-evaluate per popup
                return !!root.editorVm && root.editorVm.canDeletePlate(root.editorVm.contextPlateIndex)
            }
            onTriggered: root.requestConfirmDeletePlate()
        }
        MenuSeparator { }
        CxMenu {
            title: qsTr("Add Primitive")
            enabled: root.ctxAvail("plateAddPrimitive")
            // Same INVALID-typed submenu as the default menu (upstream
            // create_plate_menu reuses append_submenu_add_generic with
            // ModelVolumeType::INVALID, :1789): six primitives plus Text/SVG.
            CxMenuItem { text: qsTr("Cube"); onTriggered: root.requestAddPrimitive(0, -1) }
            CxMenuItem { text: qsTr("Cylinder"); onTriggered: root.requestAddPrimitive(2, -1) }
            CxMenuItem { text: qsTr("Sphere"); onTriggered: root.requestAddPrimitive(1, -1) }
            CxMenuItem { text: qsTr("Cone"); onTriggered: root.requestAddPrimitive(3, -1) }
            CxMenuItem { text: qsTr("Disc"); onTriggered: root.requestAddPrimitive(5, -1) }
            CxMenuItem { text: qsTr("Torus"); onTriggered: root.requestAddPrimitive(4, -1) }
            MenuSeparator { }
            // INVALID-typed Text / SVG (GUI_Factories.cpp:689-697): with no
            // object to attach to they create a new text / SVG object.
            CxMenuItem {
                text: qsTr("Text")
                onTriggered: root.editorVm.addTextObjectToContextPlate()
            }
            CxMenuItem {
                text: qsTr("SVG")
                onTriggered: root.requestAddSvgObject()
            }
        }
        CxMenu {
            title: qsTr("Add Handy models")
            enabled: root.ctxAvail("plateHandyModels")
            CxMenuItem { text: qsTr("Orca Cube"); onTriggered: root.addHandyModel("orca-cube") }
            CxMenuItem { text: qsTr("OrcaSliced Combo"); onTriggered: root.addHandyModel("orca-sliced-combo") }
            CxMenuItem { text: qsTr("Orca Badge"); onTriggered: root.addHandyModel("orca-badge") }
            CxMenuItem { text: qsTr("Orca Tolerance Test"); onTriggered: root.addHandyModel("orca-tolerance-test") }
            CxMenuItem { text: qsTr("3DBenchy"); onTriggered: root.addHandyModel("3dbenchy") }
            CxMenuItem { text: qsTr("Cali Cat"); onTriggered: root.addHandyModel("cali-cat") }
            CxMenuItem { text: qsTr("Autodesk FDM Test"); onTriggered: root.addHandyModel("autodesk-fdm-test") }
            CxMenuItem { text: qsTr("Voron Cube"); onTriggered: root.addHandyModel("voron-cube") }
            CxMenuItem { text: qsTr("Stanford Bunny"); onTriggered: root.addHandyModel("stanford-bunny") }
            CxMenuItem { text: qsTr("Orca String Hell"); onTriggered: root.addHandyModel("orca-string-hell") }
        }
        CxMenuItem {
            text: qsTr("Add Models")
            enabled: root.ctxAvail("plateAddModels")
            onTriggered: root.requestAddModels()
        }
        CxMenuItem {
            text: qsTr("Replace all with 3D files...")
            enabled: root.ctxAvail("plateReplaceAll")
            onTriggered: root.requestReplaceAll()
        }
        CxMenuItem {
            text: {
                const tick = root.menuRefreshTick  // G-07: re-evaluate per popup
                return (root.editorVm && root.editorVm.isPlateLocked(root.editorVm.contextPlateIndex))
                       ? qsTr("Unlock") : qsTr("Lock")
            }
            enabled: root.ctxAvail("plateLock")
            onTriggered: root.editorVm.togglePlateLocked(root.editorVm.contextPlateIndex)
        }
        CxMenuItem {
            text: qsTr("Edit Plate Name")
            enabled: root.ctxAvail("plateRename")
            onTriggered: root.requestRenamePlate()
        }
        // Qt6-only tail retained under test locks (upstream has none of
        // these): Paste stays because QmlUiAuditTests.cpp:2104-2106 requires
        // the pasteToContextPlate( route; the plate lifecycle trio stays
        // because :3025-3029 requires clonePlate(/movePlate(/setPlatePrintable(.
        CxMenuItem {
            text: qsTr("Paste")
            enabled: root.ctxAvail("paste")
            onTriggered: root.editorVm.pasteToContextPlate()
        }
        CxMenuItem {
            text: {
                const tick = root.menuRefreshTick  // G-07: re-evaluate per popup
                return (root.editorVm && root.editorVm.isPlatePrintable(root.editorVm.contextPlateIndex))
                       ? qsTr("Set plate unprintable") : qsTr("Set plate printable")
            }
            enabled: root.ctxAvail("platePrintable")
            onTriggered: root.editorVm.setPlatePrintable(root.editorVm.contextPlateIndex,
                !root.editorVm.isPlatePrintable(root.editorVm.contextPlateIndex))
        }
        CxMenuItem {
            text: qsTr("Clone plate")
            enabled: root.editorVm && root.editorVm.canAddPlate
            onTriggered: root.editorVm.clonePlate(root.editorVm.contextPlateIndex)
        }
        CxMenuItem {
            objectName: "exportPlateGCodeAction"
            text: qsTr("导出该盘 G-code...")
            enabled: {
                void plateMenu.exportRevision
                return plateMenu.visible && !!root.editorVm
                        && root.editorVm.canExportPlateGCode(root.editorVm.contextPlateIndex)
            }
            onTriggered: root.editorVm.requestExportPlateGCode(root.editorVm.contextPlateIndex)
        }
        CxMenuItem {
            text: qsTr("Move plate left")
            enabled: root.editorVm && root.editorVm.contextPlateIndex > 0
            onTriggered: root.editorVm.movePlate(root.editorVm.contextPlateIndex,
                                                  root.editorVm.contextPlateIndex - 1)
        }
        CxMenuItem {
            text: qsTr("Move plate right")
            enabled: root.editorVm && root.editorVm.contextPlateIndex < root.editorVm.plateCount - 1
            onTriggered: root.editorVm.movePlate(root.editorVm.contextPlateIndex,
                                                  root.editorVm.contextPlateIndex + 1)
        }
    }

    // X2 (audit 2026-10-10 ④): the last bare Dialog in the context-menu
    // family (self-drawn chrome + stock Ok|Cancel buttons) joins CxDialog --
    // the app's single dialog-chrome contract -- with system CxButtons.
    CxDialog {
        id: instanceCountDialog
        dialogTitle: qsTr("Set number of instances")
        width: 320
        height: 190

        contentItem: ColumnLayout {
            width: instanceCountDialog.width - 32
            spacing: Theme.spacingMD

            CxSpinBox {
                id: instanceCount
                Layout.fillWidth: true
                from: 1
                to: 1000
            }

            Item { Layout.fillHeight: true }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                Item { Layout.fillWidth: true }
                CxButton {
                    text: qsTr("取消")
                    cxStyle: CxButton.Style.Secondary
                    onClicked: instanceCountDialog.reject()
                }
                CxButton {
                    text: qsTr("确定")
                    cxStyle: CxButton.Style.Primary
                    onClicked: {
                        if (root.editorVm)
                            root.editorVm.setSelectedInstanceCount(instanceCount.value)
                        instanceCountDialog.accept()
                    }
                }
            }
        }
        // G-07: refresh the spin box at open time — the one-shot declarative
        // binding captured objectInstanceCount() when the menu was built, so
        // the dialog kept showing a stale count for a different object and
        // OK silently wrote the wrong number.
        onOpened: {
            const idx = root.editorVm ? root.editorVm.selectedObjectIndex : -1
            instanceCount.value = (root.editorVm && idx >= 0)
                ? root.editorVm.objectInstanceCount(idx) : 1
        }
    }

    // P16.5: "Load..." part-import dialog for the add-volume submenus
    // (upstream ObjectList::load_subobject, GUI_Factories.cpp:680).
    Component {
        id: addPartFileDialogComp
        FileDialog {
            required property int volumeType
            objectName: "prepareAddPartFileDialog"
            title: qsTr("Select a model file to import as a part")
            nameFilters: ["Model files (*.stl *.obj *.3mf)", "All files (*)"]
            onAccepted: {
                // FB-R7-07 family: the pick decodes through the single
                // QML-side decoder Backend.urlToLocalPath, which keeps the
                // POSIX root slash and resolves CJK/spaces/% escapes
                // (QML url values expose no toLocalFile()).
                var partPath = Backend.urlToLocalPath(selectedFile)
                if (root.editorVm)
                    root.editorVm.addVolumeFromFile(root.editorVm.selectedObjectIndex,
                                                    partPath,
                                                    volumeType)
                destroy()
            }
            onRejected: destroy()
        }
    }
}
