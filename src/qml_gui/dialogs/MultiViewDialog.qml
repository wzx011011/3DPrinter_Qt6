import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import OWzx

CxDialog {
    id: root
    objectName: "multiViewDialog"
    readonly property var vm: Backend.multiView
    readonly property bool localFit: vm.vehicleMode
    readonly property bool hasFit: vm.comparisons.length > 0
    property int previewIndex: 2
    property bool confirmReview: false
    onHasFitChanged: {
        previewIndex = 2
        confirmReview = false
    }
    onClosed: confirmReview = false
    dialogTitle: qsTr("多视角重建")
    width: Math.min(720, Overlay.overlay ? Overlay.overlay.width - 48 : 720)
    padding: Theme.spacingXXL
    focus: true
    showCloseButton: !vm.busy
    closePolicy: vm.busy ? Popup.NoAutoClose : Popup.CloseOnEscape
    Connections {
        target: root.vm
        function onChanged() {
            if (!root.vm.maxAvailable)
                root.confirmReview = false
        }
        function onPlaced() {
            root.close()
            Backend.requestSelectTab(Backend.tp3DEditor)
        }
    }
    FileDialog {
        id: picker
        property int direction: 0
        nameFilters: ["PNG (*.png *.PNG)"]
        onAccepted: root.vm.selectView(direction, selectedFile)
    }
    FolderDialog {
        id: destination
        title: qsTr("选择任务导出位置")
        onAccepted: root.vm.exportTask(selectedFolder)
    }
    FolderDialog {
        id: results
        title: qsTr("选择结果包目录")
        onAccepted: root.vm.readResult(selectedFolder)
    }
    contentItem: ColumnLayout {
        spacing: Theme.spacingLG
        RowLayout {
            spacing: Theme.spacingSM
            CxButton {
                objectName: "mvExternalMode"
                text: "Pixal3D MV"
                cxStyle: CxButton.Style.Segment
                selected: !root.localFit
                enabled: !root.vm.busy
                onClicked: root.vm.vehicleMode = false
            }
            CxButton {
                objectName: "mvVehicleMode"
                text: qsTr("本地车模")
                cxStyle: CxButton.Style.Segment
                selected: root.localFit
                enabled: !root.vm.busy
                onClicked: root.vm.vehicleMode = true
            }
            Item { Layout.fillWidth: true }
            Label {
                text: "1024 × 1024 RGBA"
                color: Theme.textSecondary
            }
        }
        RowLayout {
            visible: root.localFit && !root.hasFit
            spacing: Theme.spacingSM
            CxButton {
                objectName: "mvFromViews"
                text: qsTr("四图起模")
                cxStyle: CxButton.Style.Segment
                selected: !root.vm.useTemplate
                enabled: !root.vm.busy
                onClicked: root.vm.useTemplate = false
            }
            CxButton {
                objectName: "mvTemplate"
                text: qsTr("极氪 001 模板")
                cxStyle: CxButton.Style.Segment
                selected: root.vm.useTemplate
                enabled: !root.vm.busy
                onClicked: root.vm.useTemplate = true
            }
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            visible: !root.hasFit
            text: !root.localFit
                  ? qsTr("使用等距环拍的透明 PNG，水平视场角 20°。保持相同取景，每次旋转 90°。")
                  : root.vm.useTemplate
                    ? qsTr("极氪 001 Plus · 120 mm。按前、左、后、右选择等比例透明正视图，自动对比并调整模板。")
                    : qsTr("按前、左、后、右选择等比例透明车图，保留完整车轮。根据轮廓和轮位生成 120 mm 车模，自动对比调整。")
            color: Theme.textSecondary
        }
        RowLayout {
            visible: !root.hasFit
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            Repeater {
                model: [qsTr("前"), qsTr("左"), qsTr("后"), qsTr("右")]
                delegate: ColumnLayout {
                    id: slot
                    required property int index
                    required property string modelData
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    spacing: Theme.spacingSM
                    Button {
                        id: pick
                        objectName: "mvDirection" + slot.index
                        Layout.fillWidth: true
                        Layout.preferredHeight: 126
                        enabled: !root.vm.busy
                        Accessible.name: slot.modelData
                        background: Rectangle {
                            radius: Theme.radiusMD
                            color: pick.hovered ? Theme.bgHover : Theme.bgInset
                            border.color: pick.visualFocus || pick.hovered ? Theme.accent : Theme.borderInput
                        }
                        contentItem: Image {
                            id: preview
                            source: root.vm.thumbnails[slot.index] || ""
                            fillMode: Image.PreserveAspectFit
                            Label {
                                anchors.centerIn: parent
                                visible: preview.status === Image.Null
                                text: "+"
                                font.pixelSize: Theme.fontSizeAddIcon
                                color: Theme.textSecondary
                            }
                        }
                        onClicked: {
                            picker.direction = slot.index
                            picker.open()
                        }
                    }
                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        text: slot.modelData + "   " + slot.index * 90 + "°"
                        color: Theme.textPrimary
                    }
                }
            }
        }
        Image {
            objectName: "mvFitComparison"
            visible: root.hasFit
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.preferredHeight: Math.min(328, Math.max(120, (root.Overlay.overlay?.height ?? 768) - 420))
            source: root.hasFit ? root.vm.comparisons[root.previewIndex] : ""
            asynchronous: true
            fillMode: Image.PreserveAspectFit
            cache: false
        }
        RowLayout {
            visible: root.hasFit
            spacing: Theme.spacingSM
            Label {
                text: root.vm.useTemplate ? qsTr("极氪 001 模板") : qsTr("四图起模")
                color: Theme.textPrimary
            }
            Repeater {
                model: [qsTr("初版"), qsTr("最终版"), qsTr("前侧"), qsTr("正侧"), qsTr("后侧")]
                delegate: CxButton {
                    required property int index
                    required property string modelData
                    objectName: ["mvBefore", "mvAfter", "mvFront", "mvSide", "mvRear"][index]
                    text: modelData
                    compact: true
                    cxStyle: CxButton.Style.Segment
                    selected: root.previewIndex === index
                    onClicked: root.previewIndex = index
                }
            }
        }
        Label {
            visible: root.hasFit
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: root.confirmReview
                  ? qsTr("仅本次通过 Codex CLI 向 GPT-6.3 Astra Max 发送四向对照图、两张模型预览及测量值，使用账号额度。曲面和零件在本地重建。")
                  : root.previewIndex < 2 ? qsTr("青线为模型轮廓，底图为输入视图。")
                                        : qsTr("彩色 GLB 预览。上盘使用单体 STL。")
            color: Theme.textSecondary
        }
        RowLayout {
            CxButton {
                objectName: "mvReset"
                visible: !root.confirmReview
                text: qsTr("重置")
                enabled: !root.vm.busy
                cxStyle: CxButton.Style.Secondary
                onClicked: root.vm.reset()
            }
            Item { Layout.fillWidth: true }
            CxButton {
                objectName: "mvFit"
                visible: root.localFit && !root.hasFit && !root.vm.fitting
                text: qsTr("自动建模")
                enabled: !root.vm.busy && root.vm.complete
                onClicked: root.vm.fitVehicle()
            }
            CxButton {
                objectName: "mvCancel"
                visible: root.vm.fitting
                text: qsTr("取消")
                cxStyle: CxButton.Style.Secondary
                onClicked: root.vm.cancelFit()
            }
            CxButton {
                objectName: "mvMax"
                visible: root.hasFit && !root.vm.useTemplate && !root.vm.hasReview && !root.confirmReview && !root.vm.busy
                text: qsTr("Max 视觉精修…")
                cxStyle: CxButton.Style.Secondary
                onClicked: {
                    if (root.vm.maxAvailable)
                        root.confirmReview = true
                    else
                        root.vm.refineWithMax()
                }
            }
            CxButton {
                objectName: "mvMaxDismiss"
                visible: root.confirmReview
                text: qsTr("取消")
                cxStyle: CxButton.Style.Secondary
                onClicked: root.confirmReview = false
            }
            CxButton {
                objectName: "mvMaxConfirm"
                visible: root.confirmReview
                enabled: root.vm.maxAvailable && !root.vm.busy
                text: qsTr("发送并精修")
                onClicked: {
                    root.confirmReview = false
                    root.vm.refineWithMax()
                }
            }
            CxButton {
                objectName: "mvLocalVersion"
                visible: root.vm.hasReview
                text: qsTr("本地版")
                cxStyle: CxButton.Style.Segment
                selected: !root.vm.showReview
                enabled: !root.vm.busy
                onClicked: root.vm.showReview = false
            }
            CxButton {
                objectName: "mvMaxVersion"
                visible: root.vm.hasReview
                text: qsTr("Max 精修版")
                cxStyle: CxButton.Style.Segment
                selected: root.vm.showReview
                enabled: !root.vm.busy
                onClicked: root.vm.showReview = true
            }
            CxButton {
                objectName: "mvOpenResult"
                visible: root.hasFit && !root.confirmReview
                text: qsTr("打开结果目录")
                cxStyle: CxButton.Style.Secondary
                enabled: !root.vm.busy
                onClicked: root.vm.revealResult()
            }
            CxButton {
                objectName: "mvExport"
                visible: !root.localFit
                text: qsTr("导出任务包")
                enabled: !root.vm.busy && root.vm.complete
                onClicked: destination.open()
            }
        }
        Rectangle { visible: !root.localFit || root.hasFit; Layout.fillWidth: true; implicitHeight: 1; color: Theme.borderSubtle }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.textSecondary
            visible: !root.localFit
            text: qsTr("请在外部运行推理。已有结果包可直接选择目录，校验后将定标 STL 放入当前盘。")
        }
        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            wrapMode: Text.WrapAnywhere
            textFormat: Text.PlainText
            color: root.vm.error ? Theme.statusError : Theme.textPrimary
            objectName: "mvStatus"
            text: root.vm.busy ? (root.vm.fitProgress || qsTr("处理中…")) : (root.vm.error || root.vm.message)
        }
        RowLayout {
            CxButton {
                objectName: "mvImport"
                visible: !root.localFit
                text: qsTr("读取结果包")
                enabled: !root.vm.busy
                cxStyle: CxButton.Style.Secondary
                onClicked: results.open()
            }
            Item { Layout.fillWidth: true }
            CxButton {
                objectName: "mvPlace"
                visible: (!root.localFit || root.hasFit) && !root.confirmReview
                text: qsTr("放入当前盘")
                enabled: !root.vm.busy && root.vm.master.length > 0 && Backend.canImport
                onClicked: root.vm.place()
            }
        }
    }
}
