import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import OWzx

// FeatureType legend visibility list, ported 1:1 from the upstream
// GCodeViewer render_legend FeatureType case (GCodeViewer.cpp:3160,
// :3915-3958): a "Line Type | Time | % | Usage | Display" header row followed
// by the per-extrusion-role rows and the option rows, each toggled by an eye
// icon in the trailing Display column (GCodeViewer.cpp:3310-3318, glyphs
// im_visible/im_hidden). Upstream renders the list directly in the legend
// window with no CollapsingHeader (grep: 0 hits in GCodeViewer.cpp), so this
// component is a plain column too. The Travel option row stays in StatsPanel
// (upstream Travels is the first option row, GCodeViewer.cpp:3941-3956; the
// Qt6 toggle is test-locked there, QmlUiAuditTests.cpp:11042-11043).
Column {
    id: root
    required property var previewVm

    readonly property bool sectionAvailable: previewVm
        ? (previewVm.roleVisibilityAvailable || previewVm.moveVisibilityAvailable)
        : false

    // Geometry ported from the upstream FeatureType legend: swatch side is
    // icon_size - 2 where icon_size = GetTextLineHeight()*0.7 (GCodeViewer.cpp
    // :3205 + the ~1px inset AddRectFilled at :3267-3268); the Display column
    // reserves 16px (append_headers Dummy, :3366-3369); rows inset by
    // window_padding*3 on the left (:3263).
    readonly property int swatchSize: Math.max(1, Math.round(Theme.fontSizeSM * 0.7) - 2)
    readonly property int eyeCell: 16
    readonly property int rowInset: 12
    readonly property var roles: root.previewVm && root.previewVm.roleVisibilityAvailable
                                 ? root.previewVm.roleVisibilities : []

    visible: sectionAvailable
    spacing: Theme.spacingXS

    FontMetrics { id: bodyFont; font.pixelSize: Theme.fontSizeSM }
    FontMetrics { id: headerFont; font.pixelSize: Theme.fontSizeSM; font.bold: true }

    // Measure the displayed values once per column. Keep a common right edge
    // for every row, including the option counts and the header.
    function columnWidth(key, title, minimum) {
        let result = Math.max(minimum, headerFont.advanceWidth(title))
        for (const role of root.roles)
            result = Math.max(result, bodyFont.advanceWidth(role[key]))
        return Math.ceil(result) + 1
    }

    readonly property int colTime: columnWidth("time", qsTr("时间"), 32)
    readonly property int colPercent: columnWidth("percent", "%", 24)
    readonly property int colUsageLength: columnWidth("usageLength", qsTr("用量"), 40)
    readonly property int colUsageWeight: columnWidth("usageWeight", "", 30)
    readonly property int labelStart: rowInset + swatchSize + Theme.spacingSM
    readonly property int labelEnd: width - eyeCell - Theme.spacingXS
    readonly property real columnScale: Math.max(0, Math.min(1,
        (labelEnd - labelStart - 3 * Theme.spacingXS)
        / (colTime + colPercent + colUsageLength + colUsageWeight)))

    function visibleMoveCount(kind) {
        return previewVm && previewVm.moveVisibilityAvailable ? previewVm.moveCountOfKind(kind) : 0
    }

    component ValueCell: Text {
        required property bool header
        required property int columnWidth
        width: Math.floor(columnWidth * root.columnScale)
        // A Row skips zero-height children. Reserve the empty cells too.
        height: Math.max(1, implicitHeight)
        font: header ? headerFont.font : bodyFont.font
        color: header ? Theme.textPrimary : Theme.textSecondary
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
    }

    component LegendRow: Item {
        id: row
        property bool header: false
        property string label: ""
        property color swatch: Theme.textPrimary
        property bool checked: true
        property string timeText: ""
        property string percentText: ""
        property int moveCount: -1
        property string lengthText: moveCount >= 0 ? String(moveCount) : ""
        visible: moveCount !== 0
        property string weightText: ""
        signal toggled(bool checked)

        // Option rows have no time or percent, so their names can use both
        // empty cells. Longer names get the full first line above the values.
        readonly property real inlineWidth: stats.x - root.labelStart - Theme.spacingXS
            + (!timeText && !percentText ? lengthCell.x : 0)
        readonly property bool twoLines: nameText.implicitWidth > inlineWidth
        width: root.width
        height: Math.max(22, 4 + (twoLines ? nameText.height + stats.height
                                            : Math.max(nameText.height, stats.height)))

        TapHandler {
            enabled: !row.header
            onTapped: row.toggled(!row.checked)
        }

        Rectangle {
            visible: !row.header
            x: root.rowInset
            y: nameText.y + (nameText.height - height) / 2
            width: root.swatchSize
            height: width
            color: row.swatch
        }
        Text {
            id: nameText
            objectName: "previewLegendLabel"
            x: root.labelStart
            y: row.twoLines ? 2 : (row.height - height) / 2
            width: Math.max(1, row.twoLines ? root.labelEnd - x : row.inlineWidth)
            text: row.label
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            font: row.header ? headerFont.font : bodyFont.font
            color: Theme.textPrimary
        }

        Row {
            id: stats
            x: root.labelEnd - width
            y: row.twoLines ? nameText.y + nameText.height : (row.height - height) / 2
            spacing: Theme.spacingXS

            ValueCell {
                objectName: "previewLegendTime"
                columnWidth: root.colTime
                header: row.header
                text: row.timeText
            }
            ValueCell {
                objectName: "previewLegendPercent"
                columnWidth: root.colPercent
                header: row.header
                text: row.percentText
            }
            ValueCell {
                id: lengthCell
                objectName: "previewLegendLength"
                columnWidth: root.colUsageLength
                header: row.header
                text: row.lengthText
            }
            ValueCell {
                objectName: "previewLegendWeight"
                columnWidth: root.colUsageWeight
                header: row.header
                text: row.weightText
            }
        }
        Image {
            objectName: "previewLegendEye"
            visible: !row.header
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            width: root.eyeCell
            height: width
            source: row.checked ? "qrc:/qml/assets/icons/im_visible.svg"
                                : "qrc:/qml/assets/icons/im_hidden.svg"
            sourceSize: Qt.size(root.eyeCell, root.eyeCell)
            fillMode: Image.PreserveAspectFit
        }
    }

    LegendRow {
        objectName: "previewLegendHeader"
        header: true
        label: qsTr("线型")
        timeText: qsTr("时间")
        percentText: "%"
        lengthText: qsTr("用量")
    }
    Rectangle {
        width: parent.width
        height: 1
        color: Theme.borderSubtle
    }

    Repeater {
        model: root.roles
        delegate: LegendRow {
            id: roleVisibilityRow
            required property var modelData
            objectName: "previewRoleRow" + modelData.roleIndex
            label: modelData.label
            checked: modelData.visible
            swatch: modelData.color
            timeText: modelData.time
            percentText: modelData.percent
            lengthText: modelData.usageLength
            weightText: modelData.usageWeight
            onToggled: if (root.previewVm)
                root.previewVm.toggleRoleVisibility(roleVisibilityRow.modelData.roleIndex)
        }
    }

    // Option rows in the upstream EOptionType enum order (Types.hpp:164-175,
    // m_options is sorted, ViewerImpl.cpp:1054-1056): Wipes(1), Retractions(2),
    // Unretractions(3), Seams(4), ToolChanges(5). Travels(0) stays in
    // StatsPanel (test lock, QmlUiAuditTests.cpp:11042-11043). Colors are the
    // upstream DEFAULT_OPTIONS_COLORS values (ViewerImpl.cpp:307-319).
    LegendRow {
        label: qsTr("擦料 (Wipe)")
        swatch: Theme.visibilityTypeColors[0]  // upstream Wipes (255,255,0)
        checked: root.previewVm ? root.previewVm.showWipeMoves : false
        objectName: "previewWipeRow"
        moveCount: root.visibleMoveCount(4)
        onToggled: function(checked) { if (root.previewVm) root.previewVm.setShowWipeMoves(checked) }
    }
    LegendRow {
        label: qsTr("回抽 (Retract)")
        swatch: Theme.visibilityTypeColors[1]  // upstream Retractions (205,34,214)
        checked: root.previewVm ? root.previewVm.showRetractMoves : true
        objectName: "previewRetractRow"
        moveCount: root.visibleMoveCount(2)
        onToggled: function(checked) { if (root.previewVm) root.previewVm.setShowRetractMoves(checked) }
    }
    LegendRow {
        label: qsTr("取消回抽 (Unretract)")
        swatch: Theme.visibilityTypeColors[2]  // upstream Unretractions (73,173,207)
        checked: root.previewVm ? root.previewVm.showUnretractMoves : true
        objectName: "previewUnretractRow"
        moveCount: root.visibleMoveCount(3)
        onToggled: function(checked) { if (root.previewVm) root.previewVm.setShowUnretractMoves(checked) }
    }
    LegendRow {
        label: qsTr("接缝 (Seam)")
        swatch: Theme.visibilityTypeColors[3]  // upstream Seams (230,230,230)
        checked: root.previewVm ? root.previewVm.showSeamMarks : true
        objectName: "previewSeamRow"
        moveCount: root.visibleMoveCount(5)
        onToggled: function(checked) { if (root.previewVm) root.previewVm.setShowSeamMarks(checked) }
    }
    // Filament changes row (upstream ToolChanges branch, GCodeViewer.cpp
    // :3901-3904): present only when the gcode carries tool changes (upstream
    // m_options collects ToolChange vertices, ViewerImpl.cpp:1013-1015).
    LegendRow {
        label: qsTr("换料 (Filament changes)")
        swatch: Theme.visibilityTypeColors[4]  // upstream ToolChanges (193,190,99)
        checked: root.previewVm ? root.previewVm.showToolChanges : true
        objectName: "previewToolChangeRow"
        moveCount: root.previewVm && root.previewVm.moveVisibilityAvailable ? root.previewVm.toolChangeCount : 0
        onToggled: function(checked) { if (root.previewVm) root.previewVm.setShowToolChanges(checked) }
    }
}
