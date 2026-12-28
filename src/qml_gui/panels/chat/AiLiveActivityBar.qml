import QtQuick
import QtQuick.Layouts
import OWzx
pragma ComponentBehavior: Bound

// AiLiveActivityBar.qml -- 底部实时活动条（发送即刻出现）：呼吸陶土指示点
// + 当前阶段文案 + 计时 + 紧凑停止。Layout attached properties stay at the
// ChatSidebar use site (margins depend on the surrounding column layout).
Rectangle {
    id: activityBar

    objectName: "aiLiveActivityBar"

    // Shell-provided state (Backend.aiViewModel projection + busy timestamp).
    property var aiVm
    property bool isBusy: false
    property bool needsApiKey: false
    property real busyStartedAtMs: 0

    property string elapsedText: "0.0s"

    visible: isBusy && !needsApiKey
    implicitHeight: activityRow.implicitHeight + Theme.spacingSM * 2
    radius: Theme.radiusMD
    color: Theme.bgInset
    border.width: 1
    border.color: Theme.borderSubtle

    Timer {
        running: activityBar.isBusy && activityBar.visible
        interval: 200
        repeat: true
        triggeredOnStart: true
        onTriggered: {
            if (activityBar.busyStartedAtMs > 0)
                activityBar.elapsedText =
                    ((Date.now() - activityBar.busyStartedAtMs) / 1000).toFixed(1) + "s"
        }
    }

    RowLayout {
        id: activityRow
        anchors.fill: parent
        anchors.margins: Theme.spacingSM
        anchors.leftMargin: Theme.spacingMD
        anchors.rightMargin: Theme.spacingSM
        spacing: Theme.spacingSM

        Rectangle {
            id: activityStatusDot
            Layout.preferredWidth: Theme.spacingSM
            Layout.preferredHeight: Theme.spacingSM
            radius: width / 2
            color: Theme.accent
            SequentialAnimation on opacity {
                running: activityBar.visible && !Theme.reducedMotion
                loops: Animation.Infinite
                NumberAnimation { to: 0.3; duration: 700; easing.type: Easing.InOutSine }
                NumberAnimation { to: 1.0; duration: 700; easing.type: Easing.InOutSine }
                onRunningChanged: if (!running) activityStatusDot.opacity = 1.0
            }
        }

        Text {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            text: (activityBar.aiVm && String(activityBar.aiVm.activityText || "").length > 0)
                  ? activityBar.aiVm.activityText
                  : qsTranslate("ChatSidebar", "处理中...")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            elide: Text.ElideRight
        }

        Text {
            text: activityBar.elapsedText
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeXS
            font.family: Theme.fontMono
        }

        CxButton {
            objectName: "aiLiveActivityStopButton"
            text: qsTranslate("ChatSidebar", "停止")
            cxStyle: CxButton.Style.Danger
            compact: true
            onClicked: if (activityBar.aiVm) activityBar.aiVm.cancelTurn()
        }
    }
}
