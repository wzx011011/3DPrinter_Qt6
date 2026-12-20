pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import OWzx

ColumnLayout {
    id: pane
    required property var vm
    property bool pending: false
    property string message: ""
    property var book: ({})
    readonly property var pool: vm ? vm.pool : ({})
    readonly property var draft: vm ? vm.draft : ({})
    readonly property var rolls: draft.components || []
    readonly property var weights: draft.ratiosPercent || []
    signal applied()
    spacing: Theme.spacingMD

    function start(coupon) {
        pending = true
        message = ""
        vm.startStudy(coupon, hybrid.checked)
    }
    function sample(action) {
        const key = (hybrid.checked ? "XY+Z/" : "Z/") + surface.currentIndex
        book = vm.studySample(batch.text, key, sampleId.text, actual.text, target.text, action)
        message = book.error || (!book.rows?.length ? qsTr("当前条件没有记录。") : "")
    }
    function reset() {
        book = ({})
        message = ""
    }
    Connections {
        target: pane.vm
        function onStudyFinished(applied, text) {
            pane.pending = false
            pane.message = text
            if (applied)
                pane.applied()
        }
    }

    Text {
        Layout.fillWidth: true
        text: (pane.pool.printer || "—") + "   Ø " + (pane.pool.nozzle || "—") + " mm   ·   "
              + (pane.pool.height || "—") + " mm    ·    " + pane.rolls.map((n,i) => "T" + (n-1) + "  " + pane.weights[i] + "%").join("   ")
        color: Theme.textPrimary
        font.pixelSize: Theme.fontSizeMD
        wrapMode: Text.Wrap
        font.bold: true
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingSM
        Row {
            objectName: "mixStudyStripes"
            Layout.preferredWidth: 1
            Layout.minimumWidth: 0
            Layout.fillWidth: true
            Layout.preferredHeight: 48
            clip: true
            Repeater {
                model: 12
                delegate: Row {
                    id: period
                    required property int index
                    width: parent.width / 12
                    height: parent.height
                    Repeater {
                        model: pane.rolls.length
                        delegate: Rectangle {
                            required property int index
                            width: period.width * (pane.weights[index] || 0) / 100
                            height: period.height
                            color: pane.pool.colors?.[pane.rolls[index]-1] || Theme.bgInset
                        }
                    }
                }
            }
        }
        Rectangle {
            objectName: "mixStudyPrediction"
            Layout.preferredWidth: 1
            Layout.minimumWidth: 0
            Layout.fillWidth: true
            Layout.preferredHeight: 48
            color: pane.vm?.preview.color || Theme.bgInset
            radius: Theme.radiusSM
            border.color: Theme.borderDefault
        }
    }
    Text {
        Layout.fillWidth: true
        text: qsTr("左侧为比例示意，右侧为预测色。切片后在预览中按耗材核对实际路径。")
        wrapMode: Text.Wrap
        color: Theme.textSecondary
        font.pixelSize: Theme.fontSizeSM
    }
    CxCheckBox {
        id: hybrid
        objectName: "mixStudyHybrid"
        checked: true
        text: qsTr("平缓顶面用 XY 分色，陡面保留 Z 叠层")
        onToggled: pane.reset()
    }
    Flow {
        Layout.fillWidth: true
        spacing: Theme.spacingSM
        CxButton {
            objectName: "mixStudyChart"
            text: qsTr("空盘生成色卡 · 32 × 18 mm")
            enabled: !pane.pending
            onClicked: pane.start(true)
        }
        CxButton {
            objectName: "mixStudyPaint"
            text: qsTr("涂装所选对象的全部副本")
            cxStyle: CxButton.Style.Secondary
            enabled: hybrid.checked && !pane.pending
            onClicked: pane.start(false)
        }
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
    Text {
        Layout.fillWidth: true
        text: qsTr("实测记录 · 每卷批次用 / 分隔，留出样本请另打印一份")
        color: Theme.textPrimary
        font.pixelSize: Theme.fontSizeMD
        font.bold: true
        wrapMode: Text.Wrap
    }
    RowLayout {
        Layout.fillWidth: true
        CxTextField {
            id: batch
            objectName: "mixStudyBatch"
            Layout.fillWidth: true
            Layout.minimumWidth: 80
            placeholderText: pane.rolls.length === 3 ? "A / B / C" : "A / B"
            Accessible.name: qsTr("卷料批次")
            onTextChanged: pane.reset()
        }
        CxComboBox {
            id: surface
            objectName: "mixStudySurface"
            Layout.fillWidth: true
            model: [qsTr("竖壁"), qsTr("45° 斜面"), qsTr("圆弧"), qsTr("顶面")]
            onActivated: pane.reset()
        }
        CxButton {
            objectName: "mixStudyRead"
            text: qsTr("读取")
            onClicked: pane.sample(0)
        }
    }
    RowLayout {
        Layout.fillWidth: true
        CxTextField {
            id: sampleId
            objectName: "mixStudySample"
            Layout.fillWidth: true
            placeholderText: qsTr("样本编号")
            Accessible.name: placeholderText
        }
        CxTextField {
            id: target
            objectName: "mixStudyTarget"
            Layout.fillWidth: true
            placeholderText: qsTr("目标色 #RRGGBB")
            Accessible.name: placeholderText
        }
        CxTextField {
            id: actual
            objectName: "mixStudyActual"
            Layout.fillWidth: true
            placeholderText: qsTr("实测色 #RRGGBB")
            Accessible.name: placeholderText
        }
    }
    Flow {
        Layout.fillWidth: true
        spacing: Theme.spacingSM
        Repeater {
            model: [qsTr("记录基准"), qsTr("验证留出样本"), qsTr("撤销记录")]
            delegate: CxButton {
                required property int index
                required property string modelData
                objectName: "mixStudyAction" + index
                text: modelData
                cxStyle: CxButton.Style.Secondary
                enabled: !pane.pending && (index !== 2 || !!pane.book.undo)
                onClicked: pane.sample([1,3,2][index])
            }
        }
    }
    Text {
        Layout.fillWidth: true
        text: pane.message
        objectName: "mixStudyMessage"
        visible: text.length > 0
        color: Theme.statusWarning
        font.pixelSize: Theme.fontSizeSM
        wrapMode: Text.Wrap
    }
    Repeater {
        model: (pane.book.rows || []).slice().reverse()
        delegate: RowLayout {
            id: entry
            required property var modelData
            Layout.fillWidth: true
            Rectangle {
                implicitWidth: 24
                implicitHeight: 24
                radius: Theme.radiusXS
                color: entry.modelData.actual
                border.color: Theme.borderDefault
            }
            Text {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.Wrap
                text: entry.modelData.sample + "   " + entry.modelData.actual + "    ΔE00   "
                      + qsTr("目标 %1 · 预测 %2").arg(entry.modelData.targetError.toFixed(2)).arg(entry.modelData.predictionError.toFixed(2))
                      + (entry.modelData.holdout ? "  ·  " + entry.modelData.reference + " " + entry.modelData.referenceError.toFixed(2) : "")
            }
        }
    }
}
