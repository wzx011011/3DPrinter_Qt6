import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import OWzx

Item {
    id: root
    required property var editorVm
    required property var viewport3d
    required property int gizmoPanelTopOffset

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: embossContent.implicitWidth + 24
            height: embossContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoEmboss && root.editorVm

            ColumnLayout {
                id: embossContent
                anchors.centerIn: parent
                spacing: 6

                Text { text: qsTr("文字浮雕"); color: Theme.textPrimary; font.pixelSize: Theme.fontSizeSM; font.bold: true; Layout.alignment: Qt.AlignHCenter }

                // Phase 240 (GIZ-06): in-place editing. Entering the emboss
                // gizmo with a text volume selected populates the panel from
                // that volume's TextConfiguration (upstream GLGizmoEmboss
                // on_activate loads the selected volume's configuration); the
                // button then re-generates the SAME volume instead of adding
                // a new one.
                Connections {
                    target: viewport3d
                    function onGizmoModeChanged() {
                        if (root.viewport3d.gizmoMode === GLViewport.GizmoEmboss && root.editorVm)
                            root.editorVm.loadEmbossFromSelectedVolume()
                    }
                }
                Text {
                    visible: root.editorVm && root.editorVm.embossEditingExistingVolume
                    text: qsTr("（正在编辑所选文字体积）")
                    color: Theme.statusInfo
                    font.pixelSize: Theme.fontSizeXS
                    Layout.alignment: Qt.AlignHCenter
                }

                Text { text: qsTr("文本"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxTextField { Layout.preferredWidth: 120; implicitHeight: 22; font.pixelSize: Theme.fontSizeXS; text: root.editorVm ? root.editorVm.embossText : ""; onEditingFinished: if (root.editorVm) root.editorVm.embossText = text }

                // Phase 145 (EMB-04): font selector. Populated from the system
                // font list via embossFontList(); user selection stores the path
                // into embossFontPath which the pipeline reads (Phase 144 / EMB-01).
                Text { text: qsTr("字体"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxComboBox {
                    Layout.preferredWidth: 160
                    // Lazy-populate on first show (the list can be ~200 entries).
                    model: {
                        if (!root.editorVm) return []
                        const list = root.editorVm.embossFontList()
                        return list.length > 0 ? list : [{ family: qsTr("(默认)"), path: "" }]
                    }
                    textRole: "family"
                    displayText: root.editorVm && root.editorVm.embossFontPath.length > 0 ? currentText : qsTr("(默认 arial)")
                    onActivated: if (root.editorVm && count > 0) {
                        const entry = model[index]
                        root.editorVm.embossFontPath = entry ? entry.path : ""
                    }
                }

                Text { text: qsTr("高度"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxSpinBox { Layout.preferredWidth: 80; value: root.editorVm ? root.editorVm.embossHeight : 2; from: 1; to: 20; onValueModified: if (root.editorVm) root.editorVm.embossHeight = value }

                Text { text: qsTr("深度"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxSpinBox { Layout.preferredWidth: 80; value: root.editorVm ? root.editorVm.embossDepth : 1; from: 1; to: 20; onValueModified: if (root.editorVm) root.editorVm.embossDepth = value }

                // Phase 158 (EMBO-F01): style controls — boldness slider + italic
                // checkbox + use-surface / curve-projection toggles. Boldness +
                // italic map to upstream FontProp fields and reach text2shapes.
                // use-surface + curve-projection are projection concepts the
                // upstream emboss library has no primitive for; they are
                // persisted into TextConfiguration for round-trip fidelity but
                // their geometry deformation is documented-deferred.
                Text { text: qsTr("粗细"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                // Phase 168 (VS-02): migrated from raw QtQuick Slider to CxSlider
                // (consistency with peer gizmo panels — Simplify, Support paint).
                CxSlider {
                    Layout.preferredWidth: 80
                    from: 0.0; to: 2.0; stepSize: 0.1
                    value: root.editorVm ? root.editorVm.embossBoldness : 0.0
                    onMoved: if (root.editorVm) root.editorVm.embossBoldness = value
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    CxCheckBox {
                        text: qsTr("斜体")
                        checked: root.editorVm ? root.editorVm.embossItalic : false
                        onToggled: if (root.editorVm) root.editorVm.embossItalic = checked
                    }
                    CxCheckBox {
                        text: qsTr("贴附表面")
                        checked: root.editorVm ? root.editorVm.embossUseSurface : false
                        onToggled: if (root.editorVm) root.editorVm.embossUseSurface = checked
                        ToolTip.visible: hovered
                        // Phase 165 (CW-02): was developer jargon leaking into
                        // user copy — replaced with user-appropriate text.
                        ToolTip.text: qsTr("将文字贴附到模型表面（实验性，完整效果将在后续版本提供）")
                    }
                    CxCheckBox {
                        text: qsTr("曲线投影")
                        checked: root.editorVm ? root.editorVm.embossCurveProjection : false
                        onToggled: if (root.editorVm) root.editorVm.embossCurveProjection = checked
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("沿曲面进行投影（实验性，完整效果将在后续版本提供）")
                    }
                }

                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    spacing: Theme.spacingSM
                    // Phase 173 (CL-03): 同步执行 migrated from pseudo-button to CxButton.
                    // Phase 240 (GIZ-06): when a text volume is selected this
                    // re-generates it in place (updateEmbossVolume falls back to
                    // embossSelected in create mode).
                    CxButton {
                        Layout.preferredWidth: 70
                        text: root.editorVm && root.editorVm.embossEditingExistingVolume
                              ? qsTr("重新生成") : qsTr("执行")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: if (root.editorVm) {
                            if (root.editorVm.embossEditingExistingVolume)
                                root.editorVm.updateEmbossVolume()
                            else
                                root.editorVm.embossSelected()
                        }
                    }
                    // Phase 145 (EMB-03): async 执行 — 长文本不阻塞 UI.
                    // Phase 173 (CL-03): migrated from pseudo-button to CxButton (Primary).
                    // Phase 196 (FEAT-01): spinner bound to embossRunning.
                    CxButton {
                        Layout.preferredWidth: 90
                        text: qsTr("异步执行")
                        compact: true
                        cxStyle: CxButton.Style.Primary
                        enabled: !(root.editorVm && root.editorVm.embossRunning)
                        onClicked: if (root.editorVm) root.editorVm.embossSelectedAsync()
                    }
                    CxBusyIndicator {
                        Layout.preferredWidth: 18
                        Layout.preferredHeight: 18
                        running: root.editorVm && root.editorVm.embossRunning
                        visible: running
                    }
                }

                // Phase 145 (EMB-03): status feedback for async emboss.
                // Phase 196 (FEAT-01): show running/ready state instead of static placeholder.
                Text {
                    Layout.alignment: Qt.AlignHCenter
                    text: (root.editorVm && root.editorVm.embossRunning)
                          ? qsTr("生成中…")
                          : qsTr("(输入文本后点异步执行)")
                    color: (root.editorVm && root.editorVm.embossRunning)
                           ? Theme.accent : Theme.textMuted
                    font.pixelSize: Theme.fontSizeXS
                    font.italic: true
                    visible: root.editorVm && root.editorVm.embossText.length > 0
                }
                Connections {
                    target: root.editorVm
                    // Phase 145 (EMB-03): the viewmodel handles object/mesh refresh
                    // internally on embossVolumeAdded; QML just shows user feedback.
                    function onEmbossVolumeAdded(objectIndex, volumeName) {
                        if (Backend) Backend.postNotification(qsTr("浮雕完成：") + volumeName)
                    }
                    function onEmbossVolumeFailed(reason) {
                        if (Backend) Backend.postError(qsTr("浮雕失败：") + reason, 2)
                    }
                }
            }
        }

        // MeshBoolean control panel (对齐上游 GLGizmoMeshBoolean)

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: txtContent.implicitWidth + 24
            height: txtContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoText && root.editorVm

            ColumnLayout {
                id: txtContent
                anchors.centerIn: parent
                spacing: 6

                Text { text: qsTr("文字工具"); color: Theme.textPrimary; font.pixelSize: Theme.fontSizeSM; font.bold: true; Layout.alignment: Qt.AlignHCenter }

                Text { text: qsTr("文本内容"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxTextField { Layout.preferredWidth: 120; implicitHeight: 22; font.pixelSize: Theme.fontSizeXS; text: root.editorVm ? root.editorVm.textContent : ""; onEditingFinished: if (root.editorVm) root.editorVm.textContent = text }

                Text { text: qsTr("字号"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxSpinBox { Layout.preferredWidth: 80; value: root.editorVm ? root.editorVm.textSize : 20; from: 1; to: 200; onValueModified: if (root.editorVm) root.editorVm.textSize = value }

                // Phase 173 (CL-03): migrated from Rectangle+Text+MouseArea
                // pseudo-button to CxButton (compact Secondary).
                CxButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("添加文字")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    onClicked: if (root.editorVm) root.editorVm.addTextObject()
                }
            }
        }

        // SVG import control panel (对齐上游 GLGizmoSVG)
        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: svgContent.implicitWidth + 24
            height: svgContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoSVG && root.editorVm

            ColumnLayout {
                id: svgContent
                anchors.centerIn: parent
                spacing: 6

                Text { text: qsTr("SVG 导入"); color: Theme.textPrimary; font.pixelSize: Theme.fontSizeSM; font.bold: true; Layout.alignment: Qt.AlignHCenter }

                Text { text: qsTr("文件路径"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                RowLayout {
                    spacing: 4
                    CxTextField {
                        Layout.preferredWidth: 120
                        implicitHeight: 22
                        font.pixelSize: Theme.fontSizeXS
                        text: root.editorVm ? root.editorVm.svgFilePath : ""
                        placeholderText: qsTr("选择 SVG 文件...")
                        onEditingFinished: if (root.editorVm) root.editorVm.svgFilePath = text
                    }
                    CxButton {
                        text: qsTr("浏览")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: svgFileDialog.open()
                    }
                }
                FileDialog {
                    id: svgFileDialog
                    title: qsTr("导入 SVG")
                    nameFilters: ["SVG (*.svg)"]
                    onAccepted: if (root.editorVm) root.editorVm.svgFilePath = Backend.urlToLocalPath(selectedFile)
                }

                Text { text: qsTr("缩放"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxSpinBox { Layout.preferredWidth: 80; value: root.editorVm ? root.editorVm.svgScale : 1; from: 1; to: 100; onValueModified: if (root.editorVm) root.editorVm.svgScale = value }

                // Phase 173 (CL-03): migrated from Rectangle+Text+MouseArea
                // pseudo-button to CxButton (compact Secondary).
                CxButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("导入 SVG")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    onClicked: if (root.editorVm) root.editorVm.importSVG()
                }
            }
        }

        // SLA Supports control panel (对齐上游 GLGizmoSlaSupports)

}
