import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Layouts
import OWzx

// GLGizmoFuzzySkin uses the object override before the global print preset.
Item {
    id: root

    required property var editorVm
    required property var viewport3d
    required property int gizmoPanelTopOffset

    required property Component sectionControls

    visible: Boolean(viewport3d) && viewport3d.gizmoMode === GLViewport.GizmoFuzzySkin && Boolean(editorVm)

    Rectangle {
        anchors.top: parent.top
        anchors.topMargin: root.gizmoPanelTopOffset
        anchors.horizontalCenter: parent.horizontalCenter
        width: fuzzyContent.implicitWidth + 24
        height: fuzzyContent.implicitHeight + 16
        radius: Theme.radiusMD
        color: Theme.bgFloating
        border.color: Theme.borderSubtle

        ColumnLayout {
            id: fuzzyContent
            anchors.centerIn: parent
            spacing: 6

            Text {
                text: qsTr("模糊皮肤")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
                Layout.alignment: Qt.AlignHCenter
            }

            // The fuzzy_skin reads are Q_INVOKABLEs (untracked by the QML
            // engine), so every state-dependent read goes through this tick —
            // bumped on selection changes (the gizmo activates on a
            // single-object selection) and on VM state changes (the enable
            // write lands through setScopedOptionValue). Same per-popup
            // refresh contract as the G-07 menu tick.
            property int fuzzyStateTick: 0
            Connections {
                target: root.editorVm
                function onSelectionChanged() { fuzzyContent.fuzzyStateTick++ }
                function onStateChanged() { fuzzyContent.fuzzyStateTick++ }
            }

            // EditorViewModel.FuzzySkinState mirrors the upstream
            // FuzzySkinType index order verbatim (kFuzzySkinEnumValues,
            // EditorViewModelInternal.h:136-141, PrintConfig.cpp:3906-3916):
            // 0=PaintedOnly(none), 1=Contour(external), 2=Hole, 3=ContourAndHole(all),
            // 4=AllWalls(allwalls), 5=Disabled(disabled_fuzzy — the preset
            // default, PrintConfig.cpp:3917, what the enable link clears).
            readonly property int fuzzyDisabledState: 5

            readonly property int fuzzyObjectIndex:
                root.editorVm ? root.editorVm.selectedSourceObjectIndex : -1
            readonly property int effectiveFuzzyMode: {
                void fuzzyContent.fuzzyStateTick
                if (!root.editorVm || fuzzyContent.fuzzyObjectIndex < 0)
                    return -1
                return root.editorVm.fuzzySkinEffectiveMode(fuzzyContent.fuzzyObjectIndex)
            }
            readonly property bool fuzzyHasObjectOverride: {
                void fuzzyContent.fuzzyStateTick
                return !!root.editorVm && fuzzyContent.fuzzyObjectIndex >= 0
                        && root.editorVm.fuzzySkinHasObjectOverride(fuzzyContent.fuzzyObjectIndex)
            }

            // Effective-state readout (labels mirror the upstream enum order,
            // zh terms per the upstream po).
            Text {
                text: {
                    if (fuzzyContent.effectiveFuzzyMode < 0)
                        return ""
                    const labels = [qsTr("仅绘制"), qsTr("外轮廓"), qsTr("孔"),
                                    qsTr("轮廓和孔"), qsTr("所有墙"), qsTr("禁用")]
                    const source = fuzzyContent.fuzzyHasObjectOverride
                                   ? qsTr("对象覆盖") : qsTr("全局预设")
                    return qsTr("生效模式: %1（%2）")
                            .arg(labels[fuzzyContent.effectiveFuzzyMode] || qsTr("未知"))
                            .arg(source)
                }
                color: Theme.textMuted
                font.pixelSize: Theme.fontSizeXS
                Layout.alignment: Qt.AlignHCenter
            }

            // Upstream :335-341: while the effective state is Disabled_fuzzy,
            // painted fuzzy skin cannot take effect — warning tone, and the
            // enable link stays clickable in exactly this state (the escape
            // hatch the gizmo exists for).
            Text {
                visible: fuzzyContent.effectiveFuzzyMode === fuzzyContent.fuzzyDisabledState
                text: qsTr("警告：模糊皮肤已禁用，绘制的模糊皮肤将不生效！")
                color: Theme.statusWarning
                font.pixelSize: Theme.fontSizeXS
                wrapMode: Text.WordWrap
                Layout.maximumWidth: 260
                Layout.alignment: Qt.AlignHCenter
            }
            // Upstream :342-359 (bold underlined link): writes fuzzy_skin=None
            // onto the object config while every other override stays intact,
            // then re-slices — the Qt write is enableFuzzySkinOnObject
            // (setScopedOptionValue "Painted only" + current-plate slice
            // invalidation + stateChanged).
            CxButton {
                visible: fuzzyContent.effectiveFuzzyMode === fuzzyContent.fuzzyDisabledState
                text: qsTr("为该对象启用绘制模糊皮肤")
                compact: true
                cxStyle: CxButton.Style.Chip
                onClicked: {
                    if (!root.editorVm || fuzzyContent.fuzzyObjectIndex < 0)
                        return
                    root.editorVm.enableFuzzySkinOnObject(fuzzyContent.fuzzyObjectIndex)
                    fuzzyContent.fuzzyStateTick++
                }
            }

            RowLayout {
                spacing: 6
                Layout.alignment: Qt.AlignHCenter
                Text { text: qsTr("半径:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxSlider {
                    objectName: "fuzzyBrushRadius"
                    from: 0.05; to: 20; stepSize: 0.1
                    value: root.editorVm ? root.editorVm.supportPaintCursorRadius : 2
                    implicitWidth: 100
                    onMoved: if (root.editorVm) root.editorVm.supportPaintCursorRadius = value
                }
                Text {
                    text: root.editorVm ? root.editorVm.supportPaintCursorRadius.toFixed(1) : "2.0"
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeXS
                    font.family: Theme.fontMono
                    Layout.preferredWidth: 30
                }
            }

            Loader { sourceComponent: root.sectionControls; Layout.alignment: Qt.AlignHCenter }
        }
    }
}
