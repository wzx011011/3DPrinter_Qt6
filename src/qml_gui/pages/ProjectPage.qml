import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Controls.impl as ControlsImpl
import QtQuick.Layouts
import QtQuick.Dialogs
import OWzx

Item {
    id: root
    required property var projectVm
    signal newProjectRequested()
    signal openProjectDialogRequested()
    /// Viewmodel used by project import/save actions. Passed through from main.qml.
    property var editorVm: null
    property var _fileTree: []
    // UI-review fix (2026-12-19): the tree delegates had NO click handling —
    // selecting a resource was impossible and the center panel stayed in its
    // empty state forever. ProjectViewModel.selectedFile is read-only, so the
    // selection lives locally (cleared whenever the tree reloads).
    property int _selectedTreeRow: -1
    readonly property var _selectedTreeEntry:
        _selectedTreeRow >= 0 && _selectedTreeRow < _fileTree.length
            ? _fileTree[_selectedTreeRow] : null

    function selectTreeRow(row) {
        _selectedTreeRow = row
    }

    Component.onCompleted: {
        root.reloadFileTree()
    }

    function openDialog(dlg) {
        Backend.applyIsolatedDialogFolder(dlg)
        dlg.open()
    }

    function reloadFileTree() {
        // Use Q_INVOKABLE accessors - never touch QVariantList to avoid Qt6 V4 VariantAssociationObject crash.
        // Phase 241 (PAGE-02): entries derive from the REAL loaded project
        // (project file + plates + object source modules) via
        // ProjectViewModel::refreshFileTree; empty until something loads.
        var arr = []
        var n = projectVm.fileTreeCount()
        for (let i = 0; i < n; ++i)
            arr.push({ name: projectVm.fileTreeName(i), isDir: projectVm.fileTreeIsDir(i), depth: projectVm.fileTreeDepth(i) })
        _fileTree = arr
    }

    // Phase 241 (PAGE-02): keep the tree live across project open/new/save
    // and object edits (ProjectViewModel emits projectChanged on refresh).
    Connections {
        target: root.projectVm
        function onProjectChanged() {
            root.reloadFileTree()
            // UI-review fix: the selection indexes the OLD tree; drop it so a
            // stale row is never highlighted after a reload.
            root._selectedTreeRow = -1
        }
    }

    Rectangle { anchors.fill: parent; color: Theme.bgBase }

    // PAGE-01: Project operation file dialogs. The picks decode through the
    // single QML-side decoder Backend.urlToLocalPath: it keeps the POSIX
    // root slash and resolves CJK/spaces/% escapes (FB-R7-07 family; QML
    // url values expose no toLocalFile()).

    FileDialog {
        id: importModelDlg
        objectName: "projectPageImportModelDialog"
        title: qsTr("导入模型")
        nameFilters: [qsTr("模型 (*.stl *.3mf *.obj *.glb *.amf *.step *.stp)"), qsTr("所有文件 (*)")]
        onAccepted: {
            if (root.editorVm)
                root.editorVm.loadFile(Backend.urlToLocalPath(currentFile))
        }
    }

    FileDialog {
        id: saveProjectDlg
        objectName: "projectPageSaveDialog"
        title: qsTr("保存项目")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("3MF 项目 (*.3mf)")]
        defaultSuffix: "3mf"
        onAccepted: Backend.topbarSaveProjectAs(selectedFile.toString())
    }

    // v2.4 IO-03: Model export dialog for STL/3MF/OBJ.
    FileDialog {
        id: exportModelDlg
        objectName: "projectPageExportDialog"
        title: qsTr("导出模型")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("STL (*.stl)"), qsTr("3MF (*.3mf)"), qsTr("OBJ (*.obj)")]
        onAccepted: Backend.topbarExportModel(selectedFile.toString())
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.spacingLG
        spacing: Theme.spacingMD

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 48
            color: Theme.bgPanel
            radius: Theme.radiusXXL
            border.width: 1
            border.color: Theme.borderSubtle

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: Theme.spacingSM

                // PAGE-01: Project action buttons mapped to upstream MainFrame project actions.
                Repeater {
                    model: [
                        { label: qsTr("新建项目"), action: "new" },
                        { label: qsTr("打开"), action: "open" },
                        { label: qsTr("保存"), action: "save" },
                        { label: qsTr("另存为"), action: "saveAs" },
                        { label: qsTr("导入模型"), action: "import" },
                        { label: qsTr("导出"), action: "export" }
                    ]
                    delegate: CxButton {
                        id: projectActionButton
                        required property var modelData
                        text: modelData.label
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        // UI-review fix (2026-12-19): 导出 used to open the
                        // export dialog with nothing on the plate — an action
                        // that can only fail. Gate it on real content.
                        enabled: modelData.action !== "export"
                                 || (root.editorVm && root.editorVm.modelCount > 0)
                        toolTipText: modelData.action === "export" && !enabled
                                     ? qsTr("请先导入模型后再导出") : ""
                        onClicked: {
                            switch (modelData.action) {
                                case "new":
                                    root.newProjectRequested()
                                    break
                                case "open":
                                    root.openProjectDialogRequested()
                                    break
                                case "save":
                                    // UI-review fix (2026-12-19): 保存 previously
                                    // opened the Save-As dialog even when the
                                    // project already had a writable path —
                                    // 保存 and 另存为 were literally the same
                                    // button. Overwrite in place first (upstream
                                    // MainFrame save semantics), fall back to the
                                    // dialog for a new/unsaved project.
                                    if (root.projectVm.hasWritableProjectPath)
                                        Backend.topbarSaveProject()
                                    else
                                        root.openDialog(saveProjectDlg)
                                    break
                                case "saveAs":
                                    root.openDialog(saveProjectDlg)
                                    break
                                case "import":
                                    root.openDialog(importModelDlg)
                                    break
                                case "export":
                                    // v2.4 IO-03: Export the model with the selected format.
                                    root.openDialog(exportModelDlg)
                                    break
                            }
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                Text { text: root.projectVm.isDirty ? qsTr("● 未保存") : ""; color: Theme.statusWarning; font.pixelSize: Theme.fontSizeSM; font.bold: true }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.spacingMD

            Rectangle {
                Layout.preferredWidth: 220
                Layout.fillHeight: true
                color: Theme.bgPanel
                radius: Theme.radiusXXL
                border.width: 1
                border.color: Theme.borderSubtle

                Column {
                    anchors.fill: parent
                    anchors.margins: 0
                    spacing: 0

                    Rectangle {
                        width: parent.width; height: 40; color: Theme.bgSurface; radius: Theme.radiusXXL
                        Text { anchors.verticalCenter: parent.verticalCenter; anchors.left: parent.left; anchors.leftMargin: 12
                               text: qsTr("项目资源"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; font.bold: true }
                    }

                    // Phase 241 (PAGE-02): honest empty state — no fabricated
                    // tree entries before a project is opened or a model is
                    // imported.
                    Text {
                        visible: root._fileTree.length === 0
                        text: qsTr("未加载项目：打开项目或导入模型后在此显示资源结构")
                        color: Theme.textDisabled
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.WordWrap
                        width: parent.width - 24
                        anchors.horizontalCenter: parent.horizontalCenter
                        topPadding: 16
                    }

                    ScrollView {
                        width: parent.width
                        height: parent.height - 40
                        clip: true
                        ScrollBar.vertical.policy: ScrollBar.AsNeeded

                        Column {
                            width: parent.width
                            spacing: 0

                            Repeater {
                                id: projectTreeRepeater
                                model: root._fileTree
                                // UI-review fix (2026-12-19): rows were
                                // pointer-dead (no TapHandler) — no resource
                                // could ever be selected and the center panel
                                // stayed empty forever. Click selects, Tab
                                // focuses, ↑/↓ move, Return/Space activates.
                                delegate: Rectangle {
                                    id: treeRow
                                    required property var modelData
                                    required property int index
                                    width: parent.width; height: 32
                                    radius: Theme.radiusLG
                                    color: root._selectedTreeRow === index
                                           ? Theme.bgElevated
                                           : (rowHover.hovered ? Theme.bgHover : "transparent")
                                    border.width: (root._selectedTreeRow === index || activeFocus) ? 1 : 0
                                    border.color: root._selectedTreeRow === index ? Theme.accent
                                                 : (activeFocus ? Theme.borderFocus : "transparent")
                                    activeFocusOnTab: true

                                    Row {
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.left: parent.left
                                        anchors.leftMargin: 12 + (treeRow.modelData.depth || 0) * 16
                                        spacing: 6
                                        // Icon note (UI review 2026-12-19): the
                                        // 📁/📄 emoji stay for now — the only
                                        // registered candidates are hardcoded
                                        // white/#dce5f1 stroked (topbar_file /
                                        // folder-open), invisible on light
                                        // panels, and qml_assets.qrc is shared
                                        // registration this batch must not touch.
                                        // Needs a themed file/folder icon pair.
                                        Text {
                                            text: treeRow.modelData.isDir ? "📁" : "📄"
                                            font.pixelSize: Theme.fontSizeMD
                                            anchors.verticalCenter: parent.verticalCenter
                                        }
                                        Text {
                                            text: treeRow.modelData.name
                                            color: Theme.textPrimary
                                            font.pixelSize: Theme.fontSizeSM
                                            elide: Text.ElideRight
                                            // UI-review fix: hardcoded width 160
                                            // clipped long names; derive from the
                                            // row width instead.
                                            width: treeRow.width
                                                   - 12 - (treeRow.modelData.depth || 0) * 16
                                                   - 16 - 6 - 12
                                        }
                                    }
                                    TapHandler { onTapped: root.selectTreeRow(treeRow.index) }
                                    HoverHandler { id: rowHover }
                                    Keys.onPressed: function(event) {
                                        if (event.key === Qt.Key_Return || event.key === Qt.Key_Space) {
                                            root.selectTreeRow(treeRow.index)
                                            event.accepted = true
                                        } else if (event.key === Qt.Key_Down
                                                   && treeRow.index < root._fileTree.length - 1
                                                   && projectTreeRepeater.itemAt(treeRow.index + 1)) {
                                            projectTreeRepeater.itemAt(treeRow.index + 1).forceActiveFocus()
                                            event.accepted = true
                                        } else if (event.key === Qt.Key_Up
                                                   && treeRow.index > 0
                                                   && projectTreeRepeater.itemAt(treeRow.index - 1)) {
                                            projectTreeRepeater.itemAt(treeRow.index - 1).forceActiveFocus()
                                            event.accepted = true
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: Theme.bgSurface
                radius: Theme.radiusXXL
                border.width: 1
                border.color: Theme.borderSubtle

                // Phase 172 (P2): shared empty-state component.
                // UI-review fix (2026-12-19): with a tree row selected, the
                // center area now renders the honest, locally derivable
                // details of that entry (name / type / format / owning
                // project). Per-file size / triangle-count stats need a
                // ProjectViewModel API that does not exist yet — the panel
                // does not fake them (zero-fake-data contract).
                Column {
                    anchors.centerIn: parent
                    visible: root.projectVm.selectedFile === "" && !root._selectedTreeEntry
                    spacing: Theme.spacingMD

                    ControlsImpl.IconImage {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Theme.fontSizeDisplayXL
                        height: width
                        source: "qrc:/qml/assets/icons/clipboard.svg"
                        color: Theme.textDisabled
                    }
                    CxEmptyState {
                        title: qsTr("选择文件查看详情")
                    }
                }

                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 48, 420)
                    visible: root._selectedTreeEntry !== null
                    spacing: Theme.spacingSM

                    Text {
                        Layout.fillWidth: true
                        text: root._selectedTreeEntry ? root._selectedTreeEntry.name : ""
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeLG
                        font.bold: true
                        elide: Text.ElideMiddle
                        horizontalAlignment: Text.AlignHCenter
                    }

                    Rectangle {
                        Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.borderSubtle
                    }

                    Repeater {
                        model: root._selectedTreeEntry ? [
                            [qsTr("类型"), root._selectedTreeEntry.isDir ? qsTr("目录") : qsTr("文件")],
                            [qsTr("格式"), root._selectedTreeEntry.isDir
                                           ? "—"
                                           : (String(root._selectedTreeEntry.name).split('.').pop().toUpperCase() || "—")],
                            [qsTr("所属项目"), root.projectVm.currentProjectPath || qsTr("未保存")]
                        ] : []
                        delegate: RowLayout {
                            id: detailRow
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: Theme.spacingMD
                            Text {
                                text: detailRow.modelData[0]
                                color: Theme.textDisabled
                                font.pixelSize: Theme.fontSizeSM
                                Layout.preferredWidth: 80
                            }
                            Text {
                                text: String(detailRow.modelData[1])
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSizeSM
                                elide: Text.ElideMiddle
                                Layout.fillWidth: true
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.preferredWidth: 260
                Layout.fillHeight: true
                color: Theme.bgPanel
                radius: Theme.radiusXXL
                border.width: 1
                border.color: Theme.borderSubtle

                Column {
                    anchors.fill: parent; anchors.margins: 0
                    Rectangle {
                        width: parent.width; height: 40; color: Theme.bgSurface; radius: Theme.radiusXXL
                        Text { anchors.verticalCenter: parent.verticalCenter; anchors.left: parent.left; anchors.leftMargin: 12
                               text: qsTr("属性"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; font.bold: true }
                    }

                    Column {
                        anchors.left: parent.left; anchors.right: parent.right; anchors.margins: 12
                        spacing: 8
                        topPadding: 12

                        Repeater {
                            // Phase 130 (POLISH-05) + Phase 241 (PAGE-02):
                            // Path/Format derive from currentProjectPath;
                            // Size/Modified read real QFileInfo data through
                            // ProjectViewModel (no more permanent "-").
                            model: {
                              // UI-review fix (2026-12-19): row labels were
                              // mixed English ("Path"/"Format"/"Size"/
                              // "Modified") against the Chinese page copy.
                              var p = root.projectVm.currentProjectPath
                              var fmt = p ? p.split('.').pop().toUpperCase() : "—"
                              return [
                                [qsTr("路径"), p || qsTr("无项目")],
                                [qsTr("格式"), p ? fmt : "—"],
                                [qsTr("大小"), p ? (root.projectVm.projectFileSizeText() || "—") : "—"],
                                [qsTr("修改时间"), p ? (root.projectVm.projectLastModifiedText() || "—") : "—"],
                              ]
                            }
                            delegate: Rectangle {
                                id: treePropDelegate
                                required property var modelData
                                width: parent.width
                                height: 52
                                radius: Theme.radiusXL
                                color: Theme.bgElevated
                                border.width: 1
                                border.color: Theme.borderSubtle

                                Column {
                                    anchors.fill: parent
                                    anchors.margins: Theme.spacingMD
                                    spacing: 4
                                    Text { text: treePropDelegate.modelData[0]; color: Theme.textDisabled; font.pixelSize: Theme.fontSizeXS }
                                    // UI-review fix: long paths overflowed the
                                    // card — middle-elide inside the card width.
                                    Text {
                                        width: parent.width
                                        text: treePropDelegate.modelData[1]
                                        color: Theme.textPrimary
                                        font.pixelSize: Theme.fontSizeSM
                                        elide: Text.ElideMiddle
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true; Layout.preferredHeight: 28; clip: true; color: Theme.bgPanel; radius: Theme.radiusXL; border.width: 1; border.color: Theme.borderSubtle
            Text {
                objectName: "projectBottomPathText"
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left; anchors.leftMargin: Theme.spacingLG
                anchors.right: parent.right; anchors.rightMargin: Theme.spacingLG
                elide: Text.ElideMiddle
                text: root.projectVm.currentProjectPath !== "" ? root.projectVm.currentProjectPath : qsTr("无项目")
                color: Theme.textDisabled; font.pixelSize: Theme.fontSizeXS
            }
        }
    }
}
