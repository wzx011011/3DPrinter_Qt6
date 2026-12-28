import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// Vertical layer rail for the Preview page, aligned with upstream OrcaSlicer IMSlider.
// Hosts: dual-thumb layer range slider, layer jump buttons, AND tick marks (pause /
// color-change / filament-change / custom-gcode / template). Right-clicking the
// ACTIVE slider handle opens the add menu (empty slot) or the tick edit/delete menu,
// mirroring the upstream IMSlider trigger model (IMSlider.cpp:1117-1121, :1456-1474).
// Consolidates the formerly-orphaned horizontal LayerSlider.qml tick functionality
// into this vertical source-truth-aligned rail (Phase 117, TICK-01).
Item {
    id: root
    required property var previewVm

    // Batch 4A (rail polish): measurement units from the page shell
    // (SettingsViewModel.units: 0 = metric/mm, 1 = imperial/in). The badge
    // text itself is computed in PreviewViewModel::layerRailBadgeText --
    // the rail only forwards the presentation input.
    property int measurementUnits: 0
    // The expanded analysis panel occupies the area beside the handles.
    property Item badgeHost: null
    readonly property real badgeHeight: upperBadge.height

    readonly property int totalLayers: root.previewVm ? root.previewVm.layerCount : 0
    readonly property var configuredTools: root.previewVm && root.previewVm.configuredTools || []
    readonly property var filamentBands: root.previewVm ? root.previewVm.layerRailBands : []
    readonly property bool showFilamentBands: filamentBands.length > 1
        && filamentBands.some(band => band.color !== filamentBands[0].color)
    readonly property int lastLayerIndex: Math.max(0, root.totalLayers - 1)
    readonly property bool hasTemplateGcode: root.previewVm
        && root.previewVm.fullConfig
        && String(root.previewVm.fullConfig["template_custom_gcode"] || "").length > 0

    // Tick mark editing state aligned with upstream IMSlider::render_edit_menu:
    // the tick (if any) at the ACTIVE handle's layer selects the edit menu.
    property int editMenuTickLayer: -1
    property int editMenuTickType: -1
    // Target layer for the add menu: the ACTIVE handle's layer (upstream
    // add_code_as_tick takes m_selection's handle value, IMSlider.cpp:386-392).
    property int addMenuTargetLayer: -1

    function clampedLayer(value) {
        return Math.max(0, Math.min(root.lastLayerIndex, Math.round(value)))
    }

    function commitRange(firstLayer, secondLayer) {
        if (!root.previewVm || root.totalLayers <= 0)
            return
        const minLayer = Math.min(root.clampedLayer(firstLayer), root.clampedLayer(secondLayer))
        const maxLayer = Math.max(root.clampedLayer(firstLayer), root.clampedLayer(secondLayer))
        root.previewVm.setLayerRange(minLayer, maxLayer)
    }

    // Layer of the active handle (upstream ssLower -> m_lower_value, otherwise
    // m_higher_value; Qt6 lowerHandleSelected mirrors m_selection).
    function activeHandleLayer() {
        return root.clampedLayer(layerRangeSlider.lowerHandleSelected
                                 ? layerRangeSlider.first.value
                                 : layerRangeSlider.second.value)
    }

    // Upstream IMSlider::render_menu (IMSlider.cpp:1456-1474): a tick at the
    // active handle's layer routes to the edit menu, an empty slot to the
    // add menu -- both anchored to that same handle layer.
    // Upstream GoToLayer shortcut (Shortcuts.cpp PREVIEW Shift+G):
    // GLCanvas3D::handle_shortcut opens the go-to-layer dialog.
    function openJumpToLayerDialog() { jumpToLayerDialog.open() }

    function openSliderMenu() {
        if (!root.previewVm || root.totalLayers <= 0 || root.previewVm.externalGcodeReadOnly)
            return
        var layer = root.activeHandleLayer()
        var tick = root.previewVm.tickAtLayer(layer)
        if (tick && tick.type !== undefined) {
            root.editMenuTickLayer = layer
            root.editMenuTickType = tick.type
            sliderEditMenu.popup()
        } else {
            root.addMenuTargetLayer = layer
            sliderAddMenu.popup()
        }
    }

    function removeEditMenuTick() {
        if (root.previewVm && root.editMenuTickLayer >= 0)
            root.previewVm.removeTickAtLayer(root.editMenuTickLayer)
    }

    // Handle-center hit test in railTrackHost coordinates: the right-click
    // area and the RangeSlider fill the same rect, so mapping the handle
    // center into slider space gives the click-space geometry.
    function pointOnHandle(handle, x, y) {
        if (!handle)
            return false
        var c = layerRangeSlider.mapFromItem(handle, handle.width / 2, handle.height / 2)
        return Math.abs(x - c.x) <= handle.width / 2
               && Math.abs(y - c.y) <= handle.height / 2
    }

    // Handle hover readout (layer-rail-z-labels): upstream's rail value table
    // IS the Z table (GUI_Preview.cpp:562 SetSliderValues(layers_z) into
    // IMSlider.hpp:212 m_values) and each handle renders "layer / Z.mm"
    // beside itself (get_label ltHeightWithLayer, IMSlider.cpp:1733-1742).
    // This rail carries the layer numbers in the bottom Label, so the Z
    // readout rides the handle hover tooltip. The elapsed-time line uses the
    // same layer-START boundary as the tick tooltip below: handles and ticks
    // both sit at the start of their layer, so the elapsed time is the one
    // accumulated BEFORE that layer begins (IMSlider.cpp:774-781).
    function handleReadoutText(layerIdx) {
        if (!root.previewVm || layerIdx < 0 || layerIdx > root.lastLayerIndex)
            return ""
        const zPart = qsTr("Z: %1 mm").arg(root.previewVm.layerZAt(layerIdx).toFixed(2))
        const timePart = (layerIdx > 0 && root.previewVm.layerTimeCount() > 0)
                         ? root.previewVm.layerTimeLabel(layerIdx - 1) : ""
        return timePart !== "" ? zPart + "\n" + timePart : zPart
    }

    // Z span of the current layer range for the bottom Label tooltip.
    function rangeZLabel() {
        if (!root.previewVm || root.totalLayers <= 0)
            return ""
        const zMin = root.previewVm.layerZAt(root.previewVm.currentLayerMin).toFixed(2)
        const zMax = root.previewVm.layerZAt(root.previewVm.currentLayerMax).toFixed(2)
        return zMin === zMax
               ? qsTr("Z: %1 mm").arg(zMin)
               : qsTr("Z: %1 - %2 mm").arg(zMin).arg(zMax)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacingXS

        CxStepButton {
            id: topLayerButton
            objectName: "previewTopLayerButton"
            label: "|^"
            tooltip: qsTr("Top layer")
            preferredWidth: 30
            preferredHeight: 24
            smallFont: true
            controlEnabled: root.previewVm && root.totalLayers > 0
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("跳到顶层")
            Accessible.focusable: topLayerButton.controlEnabled
            Accessible.focused: topLayerButton.activeFocus
            Accessible.onPressAction: if (topLayerButton.controlEnabled) topLayerButton.triggered()
            onTriggered: root.previewVm.jumpToLayer(root.totalLayers)
        }

        CxStepButton {
            id: singleLayerButton
            objectName: "previewSingleLayerButton"
            label: root.previewVm && root.previewVm.singleLayer ? "1" : "↕"
            tooltip: qsTr("Toggle single layer")
            preferredWidth: 30
            preferredHeight: 24
            smallFont: true
            controlEnabled: root.previewVm && root.totalLayers > 0
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("切换单层显示")
            Accessible.checkable: true
            Accessible.checked: !!(root.previewVm && root.previewVm.singleLayer)
            Accessible.focusable: singleLayerButton.controlEnabled
            Accessible.focused: singleLayerButton.activeFocus
            Accessible.onPressAction: if (singleLayerButton.controlEnabled) singleLayerButton.triggered()
            onTriggered: root.previewVm.setSingleLayer(!root.previewVm.singleLayer)
        }

        Label {
            Layout.alignment: Qt.AlignHCenter
            text: root.totalLayers
            color: Theme.accentLight
            font.pixelSize: Theme.fontSizeSM
            font.bold: true
            Accessible.name: qsTr("总层数 %1").arg(root.totalLayers)
            // layer-rail-z-labels: Z of the top layer -- the Z readout of the
            // top-most slider position (upstream renders each handle's Z via
            // get_label ltHeightWithLayer, IMSlider.cpp:1733-1742).
            HoverHandler { id: topLayerHover }
            ToolTip.visible: topLayerHover.hovered
            ToolTip.delay: 400
            ToolTip.text: root.previewVm && root.totalLayers > 0
                ? qsTr("Z: %1 mm").arg(root.previewVm.layerZAt(root.lastLayerIndex).toFixed(2))
                : ""
        }

        CxStepButton {
            id: layerUpButton
            objectName: "previewLayerUpButton"
            label: "+"
            tooltip: qsTr("Move layer range up")
            preferredWidth: 30
            preferredHeight: 24
            smallFont: true
            controlEnabled: root.previewVm && root.totalLayers > 0
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("层范围上移")
            Accessible.focusable: layerUpButton.controlEnabled
            Accessible.focused: layerUpButton.activeFocus
            Accessible.onPressAction: if (layerUpButton.controlEnabled) layerUpButton.triggered()
            onTriggered: root.previewVm.moveLayerRange(1)
        }

        // Vertical dual-thumb layer range slider with overlaid tick marks.
        // The RangeSlider track hosts both the range thumbs and the tick Repeater.
        Item {
            id: railTrackHost
            Layout.fillHeight: true
            Layout.preferredWidth: 30
            Layout.alignment: Qt.AlignHCenter

            // Track geometry (vertical: height is the long axis).
            readonly property real trackMargin: 8
            readonly property real trackHeight: Math.max(0, height - trackMargin * 2)

            RangeSlider {
                id: layerRangeSlider
                objectName: "previewLayerRangeSlider"
                anchors.fill: parent
                orientation: Qt.Vertical
                from: 0
                to: root.lastLayerIndex
                stepSize: 1
                snapMode: RangeSlider.SnapAlways
                enabled: root.previewVm && root.totalLayers > 0
                activeFocusOnTab: true
                padding: 0

                background: Item {
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: railTrackHost.trackMargin
                        width: 4
                        height: railTrackHost.trackHeight
                        radius: width / 2
                        color: Theme.borderDefault
                    }
                    Rectangle {
                        objectName: "previewLayerSelection"
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: railTrackHost.trackMargin + layerRangeSlider.second.visualPosition * railTrackHost.trackHeight
                        width: 4
                        height: Math.max(2, (layerRangeSlider.first.visualPosition
                                             - layerRangeSlider.second.visualPosition) * railTrackHost.trackHeight)
                        radius: width / 2
                        color: Theme.accent
                        visible: layerRangeSlider.enabled
                    }
                }

                first.handle: LayerHandle { lower: true }
                second.handle: LayerHandle { lower: false }

                property bool lowerHandleSelected: false
                property bool _syncingFromVm: false
                property real _lastFrom: 0
                property real _lastTo: 0
                // Expose the active handle layer on `value` so Qt's default
                // QAccessibleQuickItem::currentValue/setCurrentValue (which
                // reads and writes property "value") drives the real layer
                // range instead of a dead dynamic property.
                property real value: 0
                Accessible.role: Accessible.Slider
                Accessible.name: qsTr("预览层范围")
                Accessible.description: root.previewVm && root.totalLayers > 0
                    ? (root.previewVm.singleLayer
                       ? qsTr("第 %1 层，共 %2 层").arg(root.previewVm.currentLayerMax + 1).arg(root.totalLayers)
                       : qsTr("第 %1 至 %2 层，共 %3 层").arg(root.previewVm.currentLayerMin + 1).arg(root.previewVm.currentLayerMax + 1).arg(root.totalLayers))
                    : qsTr("无预览层数据")
                Accessible.focusable: layerRangeSlider.enabled
                Accessible.focused: layerRangeSlider.activeFocus
                Accessible.onIncreaseAction: {
                    if (root.previewVm && root.totalLayers > 0)
                        layerRangeSlider.commitHandleValue(layerRangeSlider.lowerHandleSelected,
                                                           root.activeHandleLayer() + 1)
                }
                Accessible.onDecreaseAction: {
                    if (root.previewVm && root.totalLayers > 0)
                        layerRangeSlider.commitHandleValue(layerRangeSlider.lowerHandleSelected,
                                                           root.activeHandleLayer() - 1)
                }
                // G-07: the handles are synced IMPERATIVELY from the viewmodel
                // (syncFromVm below). The original declarative value bindings
                // broke permanently on the first user drag — RangeSlider writes
                // value imperatively while dragging, which severed the binding,
                // after which jump-to-layer/playback/plate switches no longer
                // moved the thumbs.
                function syncValueProxy() {
                    if (!root.previewVm)
                        return
                    const target = root.activeHandleLayer()
                    if (layerRangeSlider.value === target)
                        return
                    layerRangeSlider._syncingFromVm = true
                    layerRangeSlider.value = target
                    layerRangeSlider._syncingFromVm = false
                }
                function syncFromVm() {
                    if (!root.previewVm)
                        return
                    layerRangeSlider._lastFrom = layerRangeSlider.from
                    layerRangeSlider._lastTo = layerRangeSlider.to
                    if (layerRangeSlider.first.pressed || layerRangeSlider.second.pressed) {
                        layerRangeSlider.syncValueProxy()
                        return
                    }
                    layerRangeSlider._syncingFromVm = true
                    if (layerRangeSlider.first.value !== root.previewVm.currentLayerMin)
                        layerRangeSlider.first.value = root.previewVm.currentLayerMin
                    if (layerRangeSlider.second.value !== root.previewVm.currentLayerMax)
                        layerRangeSlider.second.value = root.previewVm.currentLayerMax
                    const activeTarget = root.activeHandleLayer()
                    if (layerRangeSlider.value !== activeTarget)
                        layerRangeSlider.value = activeTarget
                    layerRangeSlider._syncingFromVm = false
                }
                function commitHandleValue(isLower, newValue) {
                    if (layerRangeSlider._syncingFromVm || !root.previewVm || root.totalLayers <= 0)
                        return
                    const layer = root.clampedLayer(newValue)
                    layerRangeSlider.lowerHandleSelected = isLower
                    if (root.previewVm.singleLayer) {
                        root.commitRange(layer, layer)
                    } else {
                        const targetFirst = isLower ? layer : root.clampedLayer(layerRangeSlider.first.value)
                        const targetSecond = isLower ? root.clampedLayer(layerRangeSlider.second.value) : layer
                        root.commitRange(targetFirst, targetSecond)
                    }
                    // Re-sync so out-of-range AX writes clamp back immediately
                    // even when ViewModel::setLayerRange is a no-op.
                    layerRangeSlider.syncFromVm()
                }
                Component.onCompleted: syncFromVm()
                Connections {
                    target: root.previewVm
                    function onLayerRangeChanged() { layerRangeSlider.syncFromVm() }
                }
                first.onPressedChanged: {
                    if (layerRangeSlider.first.pressed) {
                        layerRangeSlider.lowerHandleSelected = true
                        layerRangeSlider.syncValueProxy()
                    }
                }
                second.onPressedChanged: {
                    if (layerRangeSlider.second.pressed) {
                        layerRangeSlider.lowerHandleSelected = false
                        layerRangeSlider.syncValueProxy()
                    }
                }
                first.onMoved: layerRangeSlider.commitHandleValue(true, layerRangeSlider.first.value)
                second.onMoved: layerRangeSlider.commitHandleValue(false, layerRangeSlider.second.value)
                first.onValueChanged: {
                    if (layerRangeSlider._syncingFromVm || !root.previewVm || root.totalLayers <= 0)
                        return
                    if (layerRangeSlider.from !== layerRangeSlider._lastFrom
                            || layerRangeSlider.to !== layerRangeSlider._lastTo)
                        return
                    layerRangeSlider.commitHandleValue(true, layerRangeSlider.first.value)
                }
                second.onValueChanged: {
                    if (layerRangeSlider._syncingFromVm || !root.previewVm || root.totalLayers <= 0)
                        return
                    if (layerRangeSlider.from !== layerRangeSlider._lastFrom
                            || layerRangeSlider.to !== layerRangeSlider._lastTo)
                        return
                    layerRangeSlider.commitHandleValue(false, layerRangeSlider.second.value)
                }
                onValueChanged: {
                    if (layerRangeSlider._syncingFromVm || !root.previewVm || root.totalLayers <= 0)
                        return
                    if (layerRangeSlider.from !== layerRangeSlider._lastFrom
                            || layerRangeSlider.to !== layerRangeSlider._lastTo)
                        return
                    layerRangeSlider.commitHandleValue(layerRangeSlider.lowerHandleSelected,
                                                       layerRangeSlider.value)
                }
                Keys.onPressed: function(event) {
                    if (!root.previewVm || root.totalLayers <= 0)
                        return
                    const accelerated = (event.modifiers & (Qt.ShiftModifier | Qt.ControlModifier)) !== 0
                    const step = accelerated ? 5 : 1
                    const isLower = layerRangeSlider.lowerHandleSelected
                    const base = root.activeHandleLayer()
                    switch (event.key) {
                    case Qt.Key_Up:
                        layerRangeSlider.commitHandleValue(isLower, base + step)
                        event.accepted = true
                        break
                    case Qt.Key_Down:
                        layerRangeSlider.commitHandleValue(isLower, base - step)
                        event.accepted = true
                        break
                    case Qt.Key_PageUp:
                        layerRangeSlider.commitHandleValue(isLower, base + 10)
                        event.accepted = true
                        break
                    case Qt.Key_PageDown:
                        layerRangeSlider.commitHandleValue(isLower, base - 10)
                        event.accepted = true
                        break
                    case Qt.Key_Home:
                        layerRangeSlider.commitHandleValue(isLower, 0)
                        event.accepted = true
                        break
                    case Qt.Key_End:
                        layerRangeSlider.commitHandleValue(isLower, root.lastLayerIndex)
                        event.accepted = true
                        break
                    }
                }
                // RACE hardening: when `to` (lastLayerIndex) updates after the
                // stateChanged-driven syncFromVm already wrote the values, Qt
                // re-clamps them against the stale `to` -- the slider then
                // sits desynced from the VM (observed live: second.value
                // stuck at 0 with the VM at full range; dragging the upper
                // handle could no longer move the range up). Re-sync on the
                // bound change settles the final state deterministically.
                onFromChanged: syncFromVm()
                onToChanged: syncFromVm()
                // IMSlider::on_mouse_wheel changes the active handle. The rail
                // itself owns wheel input so the Backend remains the source of truth.
                WheelHandler {
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: function(event) {
                        if (root.previewVm)
                            root.previewVm.wheelLayer(event.angleDelta.y > 0 ? 1 : -1,
                                                      event.modifiers & Qt.ShiftModifier,
                                                      layerRangeSlider.lowerHandleSelected)
                        event.accepted = true
                    }
                }
            }

            component LayerHandle: Rectangle {
                id: layerHandle
                required property bool lower
                readonly property var endpoint: lower ? layerRangeSlider.first : layerRangeSlider.second
                readonly property bool selected: layerRangeSlider.lowerHandleSelected === lower
                    || (root.previewVm && root.previewVm.singleLayer && !lower)
                objectName: lower ? "previewLayerLowerHandle" : "previewLayerUpperHandle"
                x: (layerRangeSlider.width - width) / 2
                y: endpoint.visualPosition * railTrackHost.trackHeight
                width: root.showFilamentBands ? 16 : 22
                height: 2 * railTrackHost.trackMargin
                radius: Theme.radiusSM
                color: endpoint.pressed ? Theme.bgPressed : Theme.bgFloating
                border.width: selected ? 2 : 1
                border.color: selected ? Theme.accent : Theme.borderDefault
                opacity: lower && root.previewVm && root.previewVm.singleLayer ? 0 : 1
                Rectangle {
                    anchors.centerIn: parent
                    width: 8
                    height: 2
                    radius: height / 2
                    color: layerHandle.selected ? Theme.accent : Theme.textSecondary
                }
            }

            // The passive strip is useful only where filament colors change.
            Repeater {
                model: root.showFilamentBands ? root.filamentBands : []
                delegate: Rectangle {
                    required property var modelData
                    objectName: "previewLayerBand" + modelData.startLayer
                    readonly property real topEdge: modelData.endLayer >= root.lastLayerIndex
                        ? 1 : (modelData.endLayer + 0.5) / Math.max(1, root.lastLayerIndex)
                    readonly property real bottomEdge: modelData.startLayer <= 0
                        ? 0 : (modelData.startLayer - 0.5) / Math.max(1, root.lastLayerIndex)
                    x: 1
                    y: railTrackHost.trackMargin + railTrackHost.trackHeight * (1 - topEdge)
                    width: 4
                    height: Math.max(0, railTrackHost.trackHeight * (topEdge - bottomEdge))
                    color: String(modelData.color)
                    HoverHandler { id: materialHover }
                    ToolTip.visible: materialHover.hovered
                    ToolTip.delay: 400
                    ToolTip.text: qsTr("耗材颜色")
                }
            }

            // layer-rail-z-labels: passive hover proxies over the two real
            // handles. The geometry is mapped from the actual handle item the
            // same way pointOnHandle maps the handle center, and the bindings
            // track the handle position so the proxy follows it during drags.
            // Plain Items + HoverHandler accept no pointer events, so the
            // drag / wheel / right-click interaction paths stay untouched.
            Item {
                id: lowerHandleProxy
                objectName: "lowerHandleHoverProxy"
                // Upstream one_layer_flag renders only the higher handle's
                // label (IMSlider.cpp:955); single-layer mode collapses both
                // handles onto the same layer, so only the upper readout shows.
                enabled: !root.previewVm || !root.previewVm.singleLayer
                readonly property var handleItem: layerRangeSlider.first.handle
                // Geometry binding: QML's dependency tracker only sees property
                // reads made in QML -- the x/y reads inside the C++
                // mapFromItem invokable are invisible to it, so a bare
                // mapFromItem binding never re-runs when the style moves the
                // handle and the proxy freezes at its completion-time position
                // (verify review 2026-10-16: TRACKS=false repro). Reading the
                // handle's x/y here at QML level first registers those change
                // signals; the mapping itself still runs through mapFromItem.
                readonly property point mappedPos: {
                    if (!handleItem)
                        return Qt.point(0, 0)
                    const handleX = handleItem.x
                    const handleY = handleItem.y
                    return layerRangeSlider.mapFromItem(handleItem, 0, 0)
                }
                x: mappedPos.x
                y: mappedPos.y
                width: handleItem ? handleItem.width : 0
                height: handleItem ? handleItem.height : 0
                HoverHandler { id: lowerHandleHover }
                ToolTip.visible: lowerHandleHover.hovered
                ToolTip.delay: 400
                ToolTip.text: qsTr("显示起始层") + "\n" + root.handleReadoutText(Math.round(layerRangeSlider.first.value))
            }

            Item {
                id: upperHandleProxy
                objectName: "upperHandleHoverProxy"
                readonly property var handleItem: layerRangeSlider.second.handle
                // See lowerHandleProxy: the QML-level x/y reads are what make
                // this binding re-run when the style moves the handle.
                readonly property point mappedPos: {
                    if (!handleItem)
                        return Qt.point(0, 0)
                    const handleX = handleItem.x
                    const handleY = handleItem.y
                    return layerRangeSlider.mapFromItem(handleItem, 0, 0)
                }
                x: mappedPos.x
                y: mappedPos.y
                width: handleItem ? handleItem.width : 0
                height: handleItem ? handleItem.height : 0
                HoverHandler { id: upperHandleHover }
                ToolTip.visible: upperHandleHover.hovered
                ToolTip.delay: 400
                ToolTip.text: (root.previewVm && root.previewVm.singleLayer ? "" : qsTr("显示结束层") + "\n")
                    + root.handleReadoutText(Math.round(layerRangeSlider.second.value))
            }

            // IMSlider.cpp:1773-1781 keeps both layer/Z values visible.
            // Dock the same labels above the legend while it is expanded.
            component HandleBadge: Rectangle {
                id: handleBadge
                readonly property bool isActive: root.previewVm
                    && !root.previewVm.singleLayer
                    && layerRangeSlider.lowerHandleSelected === activeWhenLower
                property var handleItem: null
                property bool activeWhenLower: false
                width: badgeText.implicitWidth + 10
                height: badgeText.implicitHeight + 6
                radius: Theme.radiusSM
                color: isActive ? Theme.accent : Theme.bgFloating
                border.width: 1
                border.color: isActive ? Theme.accent : Theme.borderSubtle
                opacity: root.previewVm && root.totalLayers > 0 && handleItem ? 1 : 0
                parent: root.badgeHost || railTrackHost
                x: !root.badgeHost ? -width - 4
                   : activeWhenLower ? 0 : root.badgeHost.width - width
                y: root.badgeHost ? 0
                   : activeWhenLower ? Math.max(handleTop, upperBadge.y + upperBadge.height + 2)
                   : Math.min(handleTop, Math.max(0, railTrackHost.height - height
                              - (lowerBadge.visible ? lowerBadge.height + 2 : 0)))
                readonly property real handleTop: {
                    if (!handleItem)
                        return 0
                    // QML-level x/y reads (before the C++ mapFromItem) are
                    // what make this binding re-run while the style drags
                    // the handle -- same pattern as the hover proxies above.
                    const handleX = handleItem.x
                    const handleY = handleItem.y
                    const mapped = layerRangeSlider.mapFromItem(handleItem,
                                                                handleItem.width / 2,
                                                                handleItem.height / 2)
                    return Math.max(0, mapped.y - height / 2)
                }
                Text {
                    id: badgeText
                    anchors.centerIn: parent
                    font.pixelSize: Theme.fontSizeXS
                    font.bold: true
                    // UI-review-helium P2: the active handle badge rode a
                    // hardcoded #FFFFFF; the on-accent token carries the same
                    // role (white-on-accent) through the token table.
                    color: handleBadge.isActive ? Theme.textOnAccent : Theme.textPrimary
                    text: root.previewVm && root.totalLayers > 0 && handleBadge.handleItem
                          ? root.previewVm.layerRailBadgeText(
                                Math.round(handleBadge.activeWhenLower
                                           ? layerRangeSlider.first.value
                                           : layerRangeSlider.second.value),
                                root.measurementUnits)
                          : ""
                }
            }

            HandleBadge {
                id: lowerBadge
                objectName: "previewLowerLayerBadge"
                handleItem: layerRangeSlider.first.handle
                activeWhenLower: true
                visible: opacity > 0 && (!root.previewVm || !root.previewVm.singleLayer)
            }

            HandleBadge {
                id: upperBadge
                objectName: "previewUpperLayerBadge"
                handleItem: layerRangeSlider.second.handle
                activeWhenLower: false
                visible: opacity > 0
            }

            // Tick marks rendered on the slider track, aligned with upstream IMSlider::draw_ticks.
            // Adapted from the horizontal LayerSlider.qml to the vertical orientation. Qt's
            // vertical controls increase upward, matching IMSlider::get_pos_from_value.
            Repeater {
                model: root.previewVm ? root.previewVm.tickMarks : []
                delegate: Item {
                    id: tickDelegate
                    required property var modelData
                    readonly property real tickY: railTrackHost.trackMargin
                        + (root.lastLayerIndex > 0
                           ? (1 - modelData.tick / root.lastLayerIndex) * railTrackHost.trackHeight
                           : 0)
                    readonly property int tickType: modelData.type
                    readonly property int tickLayer: modelData.tick

                    // Phase 119 (TICK-05): drag-to-relocate state. While dragging,
                    // dragY overrides the layer-derived position so the tick follows
                    // the cursor; on release the target layer is computed and
                    // previewVm.moveTick is called. A false return (target occupied
                    // or source missing) leaves tickY re-bound -> the tick snaps back.
                    property real dragY: 0
                    property bool dragging: false
                    property int dragFromLayer: -1

                    // Position the tick horizontally beside the slider, vertically at the layer.
                    x: layerRangeSlider.width / 2 + 10
                    y: dragging ? dragY : (tickY - 4)
                    width: 8
                    height: 8
                    z: dragging ? 5 : 2

                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.radiusXS
                        border.width: 1
                        border.color: Theme.bgBase
                        color: {
                            // TickType: PausePrint=0, CustomGcode=1, Template=2, ToolChange=3, ColorChange=4
                            switch(tickDelegate.tickType) {
                            case 0: return Theme.statusWarning    // PausePrint - orange
                            case 1: return Theme.accentSubtle     // CustomGcode - deep green (distinct from ColorChange)
                            case 3: return Theme.statusInfo       // ToolChange - blue
                            case 4: return (tickDelegate.modelData.color && tickDelegate.modelData.color !== "")
                                     ? tickDelegate.modelData.color : Theme.accent  // ColorChange - picked color
                            default: return Theme.textSecondary   // Template - gray
                            }
                        }
                    }

                    // Phase 238 (PREV-04): tick hover tooltip aligned with the
                    // upstream IMSlider::show_tooltip(TickCode) -- elapsed time
                    // at the END of the previous layer (ticks sit at the START
                    // of their layer) plus the type-specific gcode info
                    // (IMSlider.cpp:774-797: Pause "M601", Change Filament,
                    // Custom G-code extra, ...). Attached ToolTip form matches
                    // the BBLTopbar/GroupNavSidebar convention.
                    HoverHandler { id: tickHover }
                    ToolTip.visible: tickHover.hovered
                    ToolTip.delay: 400
                    ToolTip.text: {
                        if (!root.previewVm)
                            return ""
                        const timePart = tickLayer > 0
                            ? root.previewVm.layerTimeLabel(tickLayer - 1) : ""
                        switch (tickType) {
                        case 0: return timePart + (timePart ? "\n" : "") + qsTr("Pause") + ": M601"
                        case 1: return timePart + (timePart ? "\n" : "")
                                + qsTr("Custom G-code") + ": " + (tickDelegate.modelData.extra || "")
                        case 2: return timePart + (timePart ? "\n" : "") + qsTr("Custom Template")
                        case 3: return timePart + (timePart ? "\n" : "") + qsTr("Change Filament")
                        case 4: return timePart + (timePart ? "\n" : "") + qsTr("Color Change")
                                + ": " + (tickDelegate.modelData.color || "")
                        default: return timePart
                        }
                    }

                    // Phase 119 (TICK-05): left-button vertical drag-to-relocate,
                    // aligned with upstream IMSlider on_mouse_drag. Computes the
                    // target layer from the released y and calls previewVm.moveTick.
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -3
                        acceptedButtons: Qt.LeftButton
                        cursorShape: Qt.SizeVerCursor
                        preventStealing: true
                        onPressed: function(mouse) {
                            if (!root.previewVm || root.lastLayerIndex <= 0) return
                            tickDelegate.dragFromLayer = tickDelegate.tickLayer
                            tickDelegate.dragging = true
                            tickDelegate.dragY = tickDelegate.tickY - 4
                        }
                        onPositionChanged: function(mouse) {
                            if (!tickDelegate.dragging) return
                            // Follow the cursor vertically (map to track host coords).
                            var mapped = parent.mapToItem(railTrackHost, mouse.x, mouse.y)
                            tickDelegate.dragY = Math.max(railTrackHost.trackMargin - 4,
                                                          Math.min(mapped.y,
                                                                   railTrackHost.trackMargin + railTrackHost.trackHeight - 4))
                        }
                        onReleased: {
                            if (!tickDelegate.dragging) return
                            var relY = tickDelegate.dragY + 4 - railTrackHost.trackMargin
                            var targetLayer = Math.round((1 - relY / railTrackHost.trackHeight) * root.lastLayerIndex)
                            targetLayer = Math.max(0, Math.min(targetLayer, root.lastLayerIndex))
                            var fromLayer = tickDelegate.dragFromLayer
                            tickDelegate.dragging = false
                            // moveTick returns false when the target is occupied or
                            // the source is gone; the y re-binds to tickY -> snap back.
                            if (root.previewVm && fromLayer >= 0)
                                root.previewVm.moveTick(fromLayer, targetLayer)
                        }
                    }
                }
            }

            // Red conflict marker pill positioned on the conflict layer.
            Rectangle {
                id: conflictLayerBadge
                visible: root.previewVm && root.previewVm.hasConflict
                         && root.previewVm.conflictLayer >= 0 && root.totalLayers > 0
                x: layerRangeSlider.width / 2 - 17
                y: railTrackHost.trackMargin
                   + (root.lastLayerIndex > 0
                      ? (1 - root.previewVm.conflictLayer / root.lastLayerIndex) * railTrackHost.trackHeight
                      : 0) - 5
                width: 10
                height: 10
                radius: height / 2
                z: 4
                color: Theme.statusError
                border.width: 1
                border.color: Theme.bgBase

                MouseArea {
                    id: conflictMarkerMouse
                    anchors.fill: parent
                    anchors.margins: -3
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: if (root.previewVm) root.previewVm.jumpToConflictLayer()
                    ToolTip.visible: containsMouse
                    ToolTip.delay: 200
                    ToolTip.text: root.previewVm ? root.previewVm.conflictMessage : ""
                }
            }

            // Upstream IMSlider.cpp:1117-1121 (dual handle) / :1184-1188
            // (one-layer): the ONLY menu entry is a right-click on the ACTIVE
            // handle; a right-click on the groove or the inactive handle just
            // closes the menu (no-op here). Declared after the RangeSlider so
            // it sits above it and receives the right button -- the previous
            // z:-1 groove area could never see a click through the slider.
            MouseArea {
                id: handleMenuMA
                anchors.fill: parent
                acceptedButtons: Qt.RightButton
                onClicked: function(mouse) {
                    if (!root.previewVm || root.totalLayers <= 0)
                        return
                    var activeHandle = layerRangeSlider.lowerHandleSelected
                                       ? layerRangeSlider.first.handle
                                       : layerRangeSlider.second.handle
                    if (root.pointOnHandle(activeHandle, mouse.x, mouse.y))
                        root.openSliderMenu()
                }
            }
        }

        CxStepButton {
            id: layerDownButton
            objectName: "previewLayerDownButton"
            label: "-"
            tooltip: qsTr("Move layer range down")
            preferredWidth: 30
            preferredHeight: 24
            smallFont: true
            controlEnabled: root.previewVm && root.totalLayers > 0
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("层范围下移")
            Accessible.focusable: layerDownButton.controlEnabled
            Accessible.focused: layerDownButton.activeFocus
            Accessible.onPressAction: if (layerDownButton.controlEnabled) layerDownButton.triggered()
            onTriggered: root.previewVm.moveLayerRange(-1)
        }

        Label {
            Layout.alignment: Qt.AlignHCenter
            // Dual readout "first/last" of the current layer range, 1-based
            // like upstream's handle layer numbers (get_label
            // ltHeightWithLayer prints value + 1, IMSlider.cpp:1738).
            text: root.previewVm
                ? (root.previewVm.currentLayerMin + 1) + "/" + (root.previewVm.currentLayerMax + 1)
                : "0/0"
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeSM
            font.family: Theme.fontMono
            Accessible.name: qsTr("当前层范围 %1").arg(text)
            // layer-rail-z-labels: Z span of the current range on hover.
            HoverHandler { id: currentLayerHover }
            ToolTip.visible: currentLayerHover.hovered
            ToolTip.delay: 400
            ToolTip.text: root.rangeZLabel()
        }

        CxStepButton {
            id: firstLayerButton
            objectName: "previewFirstLayerButton"
            label: "|v"
            tooltip: qsTr("First layer")
            preferredWidth: 30
            preferredHeight: 24
            smallFont: true
            controlEnabled: root.previewVm && root.totalLayers > 0
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("跳到首层")
            Accessible.focusable: firstLayerButton.controlEnabled
            Accessible.focused: firstLayerButton.activeFocus
            Accessible.onPressAction: if (firstLayerButton.controlEnabled) firstLayerButton.triggered()
            onTriggered: root.previewVm.jumpToLayer(1)
        }
    }

    // Filament N submenu entry (upstream menu_item_with_icon, IMSlider.cpp:1529
    // / :1579): CxMenuItem look with a reserved column for the 14x14 extruder
    // color swatch. CxMenuItem itself has no icon slot, so the row is built
    // here; Triggered handling stays with each use site.
    component FilamentMenuItem: MenuItem {
        id: filamentItem
        required property var modelData
        readonly property int extruderId: modelData.extruderId
        text: qsTr("Filament %1").arg(extruderId + 1)
        implicitHeight: 28
        leftPadding: Theme.spacingLG + 16
        background: Rectangle {
            color: filamentItem.enabled && filamentItem.highlighted
                   ? (filamentItem.pressed ? Theme.bgPressed : Theme.bgHover)
                   : "transparent"
            Behavior on color { ColorAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard } }
        }
        contentItem: Text {
            text: filamentItem.text
            color: filamentItem.enabled ? Theme.textPrimary : Theme.textDisabled
            font.pixelSize: Theme.fontSizeMD
            verticalAlignment: Text.AlignVCenter
        }
        Rectangle {
            objectName: "filamentMenuSwatch"
            x: Theme.spacingLG
            y: (filamentItem.height - height) / 2
            width: 14
            height: 14
            radius: Theme.radiusXS
            color: filamentItem.modelData.color
            border.width: 1
            border.color: Theme.bgBase
        }
    }

    // Slider add menu aligned with upstream IMSlider::render_add_menu
    // (IMSlider.cpp:1483-1538): shown on right-click on the ACTIVE handle
    // when that layer has no tick. Item order 1:1 upstream: Pause, Custom
    // G-code, Template (only when configured), Jump to layer, and the Change
    // Filament submenu last. Pause / Custom G-code / Template are disabled in
    // the sequential-print draw mode (IMSlider.cpp:1492). The delegate feeds
    // the submenu row so it can be hidden per the upstream extruder-count
    // gate (nested Menu rows do not follow the child Menu's own visibility).
    CxMenu {
        id: sliderAddMenu
        delegate: CxMenuItem {
            visible: !subMenu || root.configuredTools.length > 1
        }

        CxMenuItem {
            text: qsTr("Add Pause")
            // Upstream disables the insertion items in the sequential-print
            // draw mode (menu_item_enable = m_draw_mode != dmSequentialFffPrint,
            // IMSlider.cpp:1492).
            enabled: root.previewVm && !root.previewVm.sequentialPrint
            HoverHandler { id: addPauseHover }
            ToolTip.visible: addPauseHover.hovered
            ToolTip.delay: 400
            ToolTip.text: root.previewVm && root.previewVm.sequentialPrint
                          ? qsTr("逐件打印模式不支持按层插入指令")
                          : qsTr("Insert a pause command at the beginning of this layer.")
            onTriggered: {
                if (root.previewVm && root.addMenuTargetLayer >= 0)
                    root.previewVm.addPauseAtLayer(root.addMenuTargetLayer)
            }
        }
        CxMenuItem {
            text: qsTr("Add Custom G-code")
            enabled: root.previewVm && !root.previewVm.sequentialPrint
            HoverHandler { id: addGcodeHover }
            ToolTip.visible: addGcodeHover.hovered
            ToolTip.delay: 400
            ToolTip.text: root.previewVm && root.previewVm.sequentialPrint
                          ? qsTr("逐件打印模式不支持按层插入指令")
                          : qsTr("Insert custom G-code at the beginning of this layer.")
            onTriggered: {
                customGcodeAddDialog.targetLayer = root.addMenuTargetLayer
                customGcodeAddDialog.gcodeText = ""
                customGcodeAddDialog.open()
            }
        }
        // Upstream renders this entry only when a template gcode is configured
        // (IMSlider.cpp:1506-1511).
        CxMenuItem {
            text: qsTr("Add Custom Template")
            visible: root.hasTemplateGcode
            enabled: root.previewVm && !root.previewVm.sequentialPrint
                     && root.addMenuTargetLayer >= 0
            HoverHandler { id: addTemplateHover }
            ToolTip.visible: addTemplateHover.hovered
            ToolTip.delay: 400
            ToolTip.text: root.previewVm && root.previewVm.sequentialPrint
                          ? qsTr("逐件打印模式不支持按层插入指令")
                          : qsTr("Insert template custom G-code at the beginning of this layer.")
            onTriggered: {
                if (root.previewVm && root.addMenuTargetLayer >= 0)
                    root.previewVm.addTemplateAtLayer(root.addMenuTargetLayer)
            }
        }
        // Q9: open chain for the Phase 238 color-change dialog -- the dialog
        // shipped with no .open() caller anywhere (targetLayer stayed -1 and
        // the OK guard swallowed every attempt), leaving addColorChangeAtLayer
        // -- its only Backend consumer -- unreachable from the UI. The entry
        // carries the upstream IMSlider add-menu gate semantics: the
        // sequential-print insertion gate (IMSlider.cpp:1492) plus the
        // Change Filament family's m_can_change_color gate (:1522-1523), which
        // is exactly the TICK-04 "equivalent upstream gate" the audit lock
        // demands before advertising a local Color Change action. The "..."
        // suffix marks a dialog-opening action (extruder + color picked there;
        // the tick lands on OK like upstream add_code_as_tick(ColorChange),
        // IMSlider.cpp:390-413).
        CxMenuItem {
            text: qsTr("Add Color Change...")
            enabled: root.previewVm && !root.previewVm.sequentialPrint
                     && root.previewVm.canChangeColor
                     && root.addMenuTargetLayer >= 0
            HoverHandler { id: addColorChangeHover }
            ToolTip.visible: addColorChangeHover.hovered
            ToolTip.delay: 400
            ToolTip.text: root.previewVm && root.previewVm.sequentialPrint
                          ? qsTr("逐件打印模式不支持按层插入指令")
                          : (root.previewVm && !root.previewVm.canChangeColor
                             ? qsTr("当前配置不支持按层换色/换料")
                             : qsTr("Insert a color change at the beginning of this layer."))
            onTriggered: {
                colorChangeDialog.isEditMode = false
                colorChangeDialog.targetLayer = root.addMenuTargetLayer
                colorChangeDialog.open()
            }
        }
        CxMenuItem {
            text: qsTr("Jump to layer")
            onTriggered: jumpToLayerDialog.open()
        }
        // Change Filament submenu, upstream IMSlider.cpp:1519-1534: rendered
        // only for multi-extruder profiles (row hidden otherwise) and fully
        // disabled when m_can_change_color is false. A click on Filament N
        // inserts the ToolChange tick immediately at the active handle layer.
        CxMenu {
            id: addFilamentMenu
            objectName: "previewAddFilamentMenu"
            title: qsTr("Change Filament")
            enabled: root.previewVm && root.previewVm.canChangeColor
            Instantiator {
                model: root.configuredTools
                onObjectAdded: (index, object) => addFilamentMenu.insertItem(index, object)
                onObjectRemoved: (index, object) => addFilamentMenu.removeItem(object)
                delegate: FilamentMenuItem {
                    objectName: "previewAddFilament" + extruderId
                    HoverHandler { id: addFilamentHover }
                    ToolTip.visible: addFilamentHover.hovered
                    ToolTip.delay: 400
                    ToolTip.text: qsTr("Change filament at the beginning of this layer.")
                    onTriggered: {
                        if (root.previewVm && root.addMenuTargetLayer >= 0)
                            root.previewVm.addFilamentChangeAtLayer(root.addMenuTargetLayer, extruderId)
                    }
                }
            }
        }
    }

    // Slider edit menu aligned with upstream IMSlider::render_edit_menu
    // (IMSlider.cpp:1540-1596). One entry group per tick type; ColorChange /
    // Unknown ticks render NO entries (upstream :1589-1592). The delegate
    // hides the ToolChange submenu row when the extruder-count gate hides it
    // upstream (nested Menu rows do not follow the child Menu's visibility).
    CxMenu {
        id: sliderEditMenu
        delegate: CxMenuItem {
            visible: !subMenu || (root.editMenuTickType === 3 && root.configuredTools.length > 1)
        }

        // PausePrint tick (type 0, upstream :1549-1553)
        CxMenuItem {
            text: qsTr("Delete Pause")
            visible: root.editMenuTickType === 0
            onTriggered: root.removeEditMenuTick()
        }

        // Template tick (type 2, upstream :1554-1560 -- offered only while a
        // template gcode is configured)
        CxMenuItem {
            text: qsTr("Delete Custom Template")
            visible: root.editMenuTickType === 2 && root.hasTemplateGcode
            onTriggered: root.removeEditMenuTick()
        }

        // CustomGcode tick (type 1, upstream :1561-1568)
        CxMenuItem {
            text: qsTr("Edit Custom G-code")
            visible: root.editMenuTickType === 1
            onTriggered: {
                if (!root.previewVm || root.editMenuTickLayer < 0) return
                var existing = root.previewVm.tickAtLayer(root.editMenuTickLayer)
                customGcodeEditDialog.targetLayer = root.editMenuTickLayer
                customGcodeEditDialog.gcodeText = existing.extra || ""
                customGcodeEditDialog.open()
            }
        }
        CxMenuItem {
            text: qsTr("Delete Custom G-code")
            visible: root.editMenuTickType === 1
            onTriggered: root.removeEditMenuTick()
        }

        // ToolChange tick (type 3, upstream :1569-1587): the whole block
        // exists only for multi-extruder profiles -- a single-extruder edit
        // menu stays empty like upstream. Change Filament is a submenu that
        // re-picks the tick's extruder in place (editFilamentChangeAtLayer).
        CxMenu {
            id: editFilamentMenu
            objectName: "previewEditFilamentMenu"
            title: qsTr("Change Filament")
            enabled: root.previewVm && root.previewVm.canChangeColor
            Instantiator {
                model: root.configuredTools
                onObjectAdded: (index, object) => editFilamentMenu.insertItem(index, object)
                onObjectRemoved: (index, object) => editFilamentMenu.removeItem(object)
                delegate: FilamentMenuItem {
                    objectName: "previewEditFilament" + extruderId
                    onTriggered: {
                        if (root.previewVm && root.editMenuTickLayer >= 0)
                            root.previewVm.editFilamentChangeAtLayer(root.editMenuTickLayer, extruderId)
                    }
                }
            }
        }
        CxMenuItem {
            text: qsTr("Delete Filament Change")
            visible: root.editMenuTickType === 3
                     && root.configuredTools.length > 1
            onTriggered: root.removeEditMenuTick()
        }

        // ColorChange tick (type 4): allow editing extruder/color in place or
        // deleting a previously added color change tick.
        CxMenuItem {
            text: qsTr("Edit Color Change...")
            visible: root.editMenuTickType === 4
            onTriggered: {
                if (!root.previewVm || root.editMenuTickLayer < 0) return
                var existing = root.previewVm.tickAtLayer(root.editMenuTickLayer)
                colorChangeDialog.isEditMode = true
                colorChangeDialog.targetLayer = root.editMenuTickLayer
                colorChangeDialog.selectedExtruder = existing.extruder !== undefined ? existing.extruder : 0
                colorChangeDialog.selectedColor = existing.color || ""
                colorChangeDialog.open()
            }
        }
        CxMenuItem {
            text: qsTr("Delete Color Change")
            visible: root.editMenuTickType === 4
            onTriggered: root.removeEditMenuTick()
        }
    }

    // Custom G-code add dialog aligned with the upstream IMSlider custom G-code window.
    CustomGcodeDialog {
        id: customGcodeAddDialog
        previewVm: root.previewVm
    }

    // Custom G-code edit dialog.
    CustomGcodeDialog {
        id: customGcodeEditDialog
        previewVm: root.previewVm
        dialogTitle: qsTr("Edit Custom G-code")
        isEditMode: true
    }

    // Phase 238 (PREV-04): color-change picker replacing the hardcoded
    // extruder 1 + #FF0000. Extruder row + the upstream default color palette
    // (GCodeProcessor Default_Colors, exposed by
    // PreviewViewModel::defaultColorChangePalette).
    CxDialog {
        id: colorChangeDialog

        property int targetLayer: -1
        property int selectedExtruder: 0
        property string selectedColor: ""
        property bool isEditMode: false

        dialogTitle: isEditMode ? qsTr("Edit Color Change") : qsTr("Add Color Change")
        width: 320
        modal: true

        onOpened: {
            if (!isEditMode) {
                selectedExtruder = root.previewVm ? root.previewVm.initialExtruderId() : -1
                selectedColor = root.previewVm ? root.previewVm.defaultColorChangePalette()[0] : ""
            } else if (selectedColor === "" && root.previewVm) {
                selectedColor = root.previewVm.defaultColorChangePalette()[0]
            }
            const selected = root.configuredTools.findIndex(tool => tool.extruderId === selectedExtruder)
            if (selected >= 0)
                colorTools.positionViewAtIndex(selected, ListView.Contain)
        }

        ColumnLayout {
            spacing: Theme.spacingSM

            Text {
                text: qsTr("Pick the extruder and color for layer %1:").arg(colorChangeDialog.targetLayer + 1)
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeMD
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }

            ListView {
                id: colorTools
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(6, count) * (32 + spacing)
                clip: true
                spacing: Theme.spacingSM
                model: root.configuredTools
                ScrollBar.vertical: ScrollBar {}

                delegate: Rectangle {
                    id: colorExtruderRow
                    required property var modelData
                    readonly property int extruderId: modelData.extruderId
                    objectName: "previewColorFilament" + extruderId
                    width: colorTools.width
                    height: 32
                    radius: Theme.radiusSM
                    color: colorExtruderMouse.containsMouse ? Theme.bgHover : "transparent"
                    border.width: 1
                    border.color: colorChangeDialog.selectedExtruder === colorExtruderRow.extruderId
                                   ? Theme.accent : Theme.borderSubtle

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        spacing: 8

                        Rectangle {
                            Layout.preferredWidth: 14
                            Layout.preferredHeight: 14
                            radius: Theme.radiusSM
                            color: colorExtruderRow.modelData.color
                        }
                        Text {
                            Layout.fillWidth: true
                            text: qsTr("Filament %1").arg(colorExtruderRow.extruderId + 1)
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeMD
                        }
                    }

                    MouseArea {
                        id: colorExtruderMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: colorChangeDialog.selectedExtruder = colorExtruderRow.extruderId
                    }
                }
            }

            Text {
                text: qsTr("Color")
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSizeSM
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Repeater {
                    model: root.previewVm ? root.previewVm.defaultColorChangePalette() : []

                    delegate: Rectangle {
                        id: paletteSwatch
                        required property string modelData
                        Layout.preferredWidth: 28
                        Layout.preferredHeight: 28
                        radius: Theme.radiusSM
                        color: paletteSwatch.modelData
                        border.width: colorChangeDialog.selectedColor === paletteSwatch.modelData ? 2 : 1
                        border.color: colorChangeDialog.selectedColor === paletteSwatch.modelData
                                      ? Theme.textPrimary : Theme.borderDefault

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: colorChangeDialog.selectedColor = paletteSwatch.modelData
                        }
                    }
                }
            }

            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: Theme.spacingSM

                CxButton {
                    text: qsTr("Cancel")
                    cxStyle: CxButton.Style.Secondary
                    onClicked: colorChangeDialog.close()
                }
                CxButton {
                    text: qsTr("OK")
                    highlighted: true
                    enabled: root.configuredTools.some(tool => tool.extruderId === colorChangeDialog.selectedExtruder)
                    onClicked: {
                        if (root.previewVm && colorChangeDialog.targetLayer >= 0
                                && colorChangeDialog.selectedColor !== "") {
                            if (colorChangeDialog.isEditMode) {
                                root.previewVm.editColorChangeAtLayer(
                                            colorChangeDialog.targetLayer,
                                            colorChangeDialog.selectedExtruder,
                                            colorChangeDialog.selectedColor)
                            } else {
                                root.previewVm.addColorChangeAtLayer(
                                            colorChangeDialog.targetLayer,
                                            colorChangeDialog.selectedExtruder,
                                            colorChangeDialog.selectedColor)
                            }
                        }
                        colorChangeDialog.close()
                    }
                }
            }
        }
    }

    // Phase 238 (PREV-04): Jump-to-Layer dialog (upstream
    // IMSlider::render_go_to_layer_dialog, IMSlider.cpp:1221-1313 -- a
    // number input clamped to the layer range with OK/Cancel; OK jumps the
    // layer range to the picked 1-indexed layer).
    CxDialog {
        id: jumpToLayerDialog

        dialogTitle: qsTr("Jump to Layer")
        width: 280
        modal: true

        onOpened: jumpLayerSpin.value = (root.previewVm ? root.previewVm.currentLayerMax : 0) + 1

        ColumnLayout {
            spacing: Theme.spacingSM

            Text {
                text: qsTr("Please enter the layer number (%1 - %2):")
                        .arg(1).arg(root.totalLayers)
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeMD
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }

            CxSpinBox {
                id: jumpLayerSpin
                Layout.fillWidth: true
                from: 1
                to: Math.max(1, root.totalLayers)
                editable: true
            }

            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: Theme.spacingSM

                CxButton {
                    text: qsTr("Cancel")
                    cxStyle: CxButton.Style.Secondary
                    onClicked: jumpToLayerDialog.close()
                }
                CxButton {
                    text: qsTr("OK")
                    highlighted: true
                    onClicked: {
                        if (root.previewVm && root.totalLayers > 0)
                            root.previewVm.jumpToLayer(jumpLayerSpin.value)
                        jumpToLayerDialog.close()
                    }
                }
            }
        }
    }
}
