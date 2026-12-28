import QtQuick
import QtQuick.Layouts
import OWzx
pragma ComponentBehavior: Bound

// AiSliceDoctorCard.qml -- 切片医生 confirmation card of the AI chat
// (instantiated ONLY for kind==="slice_doctor" rows). Photo-diagnosis
// PROPOSED parameter changes never apply themselves: they land here as
// reviewable rows (key, real current → suggested, reason) and are applied
// ONLY when the user confirms the selected ones, as ONE atomic transaction
// (DoctorConfigTransaction): the live context is re-validated first, any
// stale/unknown/readonly row refuses the whole batch (nothing written,
// card stays pending so the selection can be adjusted), and a successful
// batch keeps its pre-values for the one-step undo button. Dismissal never
// touches any setting. Checkbox state lives in the model row
// (setDoctorChangeChecked patches in place), so ListView recycling never
// loses the user's selection while scrolling.
Rectangle {
    id: doctorCard

    required property var entry

    // Shell-provided view model (setDoctorChangeChecked / applyDoctorChanges /
    // undoDoctorChanges / dismissDoctorChanges).
    property var aiVm

    readonly property string doctorId: String(entry.doctorId || "")
    // "pending" | "applied" | "failed" | "dismissed" (entry key "state";
    // the local alias avoids shadowing QQuickItem.state).
    readonly property string cardState: String(entry.state || "pending")
    readonly property bool isPending: cardState === "pending"
    // One-step undo is available only for a fully applied batch that kept
    // its pre-values on the card.
    readonly property bool canUndo: cardState === "applied"
                                    && entry.undo
                                    && entry.undo.applied
                                    && entry.undo.applied.length > 0
    readonly property var changes: entry.changes || []
    readonly property string summary: String(entry.summary || "")

    // Presentation-only computation from model state (count of checked rows);
    // the checked flags themselves live in the model, so this stays
    // recycling-safe.
    readonly property int checkedCount: {
        let n = 0
        for (let i = 0; i < changes.length; ++i) {
            if (Boolean(changes[i].checked))
                ++n
        }
        return n
    }
    readonly property var checkedIndices: {
        const arr = []
        for (let i = 0; i < changes.length; ++i) {
            if (Boolean(changes[i].checked))
                arr.push(i)
        }
        return arr
    }

    // UI-review fix (2026-12-19): rows carry the transaction outcome flag
    // (applied = per-row result.ok, AiViewModel DoctorRowResult patch), so
    // this is the truthful number of settings actually written — the applied
    // state line used to report changes.length (the whole proposal) even for
    // a partial batch.
    readonly property int appliedCount: {
        let n = 0
        for (let i = 0; i < changes.length; ++i) {
            if (Boolean(changes[i].applied))
                ++n
        }
        return n
    }

    function stateLine() {
        if (cardState === "applied")
            return qsTranslate("ChatSidebar", "已应用全部所选参数改动（%1 项），可一键撤销。").arg(appliedCount)
        if (cardState === "partial")
            return qsTranslate("ChatSidebar", "已应用部分改动，其余失败；详情见各行结果。")
        if (cardState === "failed")
            return qsTranslate("ChatSidebar", "本批改动被拒绝，参数未变化；详见各行原因。")
        if (cardState === "dismissed")
            return qsTranslate("ChatSidebar", "已放弃全部建议，未改动任何参数。")
        return ""
    }

    width: parent ? parent.width - Theme.spacingSM : 0
    implicitHeight: doctorCol.implicitHeight + Theme.spacingMD * 2
    radius: Theme.radiusMD
    color: Theme.bgWarningSubtle
    border.width: 1
    border.color: isPending ? Theme.statusWarning : Theme.borderSubtle

    ColumnLayout {
        id: doctorCol
        anchors.fill: parent
        anchors.margins: Theme.spacingMD
        spacing: Theme.spacingSM

        Text {
            Layout.fillWidth: true
            text: qsTranslate("ChatSidebar", "切片医生 · 参数变更确认")
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeMD
            font.bold: true
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            visible: doctorCard.summary.length > 0
            text: doctorCard.summary
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeXS
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            visible: doctorCard.isPending
            text: qsTranslate("ChatSidebar",
                              "确认后整批原子写入全局工艺参数（与设置页同一管线）；任一行无效或已过期会拒绝整批，未确认不改动任何设置。应用后可一键撤销。")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
        }

        // Review rows: tap anywhere on the row to toggle its checkbox.
        Repeater {
            model: doctorCard.changes

            delegate: Rectangle {
                id: changeRow
                required property int index
                required property var modelData
                Layout.fillWidth: true
                implicitHeight: changeInner.implicitHeight + Theme.spacingSM * 2
                radius: Theme.radiusSM
                color: doctorCard.isPending && changeMa.containsMouse
                       ? Theme.bgHover : Theme.bgCard
                border.width: 1
                border.color: modelData.applied
                              ? Theme.statusSuccess
                              : (doctorCard.isPending && modelData.checked
                                 ? Theme.borderActive : Theme.borderSubtle)
                // UI-review fix (2026-12-19): review rows were pointer-only.
                // Now tab-focusable with an inner focus ring, Space/Return
                // toggles, and VoiceOver reads CheckBox + checked state.
                activeFocusOnTab: doctorCard.isPending && !changeRow.isApplied

                Rectangle {
                    anchors.fill: parent
                    radius: changeRow.radius
                    color: "transparent"
                    border.width: 1
                    border.color: Theme.accent
                    visible: changeRow.activeFocus
                }

                Accessible.role: Accessible.CheckBox
                Accessible.name: {
                    const key = String(modelData.key || "")
                    const current = String(modelData.current || "")
                    const suggested = String(modelData.suggested || "")
                    return current.length > 0
                           ? key + "：" + current + " → " + suggested
                           : key + " → " + suggested
                }
                Accessible.checked: Boolean(modelData.checked)

                Keys.onPressed: function(event) {
                    if (event.key === Qt.Key_Space
                        || event.key === Qt.Key_Return
                        || event.key === Qt.Key_Enter) {
                        if (doctorCard.isPending && !changeRow.isApplied && doctorCard.aiVm) {
                            doctorCard.aiVm.setDoctorChangeChecked(
                                doctorCard.doctorId, changeRow.index,
                                !Boolean(changeRow.modelData.checked))
                        }
                        event.accepted = true
                    }
                }

                readonly property bool isApplied: Boolean(modelData.applied)

                MouseArea {
                    id: changeMa
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    enabled: doctorCard.isPending && !changeRow.isApplied
                    onClicked: if (doctorCard.aiVm)
                                   doctorCard.aiVm.setDoctorChangeChecked(
                                       doctorCard.doctorId, changeRow.index,
                                       !Boolean(changeRow.modelData.checked))
                }

                ColumnLayout {
                    id: changeInner
                    anchors.fill: parent
                    anchors.margins: Theme.spacingSM
                    spacing: 2

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spacingSM

                        // Checkbox affordance (state in the model row).
                        Rectangle {
                            Layout.preferredWidth: 16
                            Layout.preferredHeight: 16
                            radius: Theme.radiusSM
                            color: changeRow.modelData.checked ? Theme.accent : Theme.bgCard
                            border.width: 1
                            border.color: changeRow.modelData.checked
                                          ? Theme.accent : Theme.borderInput
                            Layout.alignment: Qt.AlignVCenter

                            Text {
                                anchors.centerIn: parent
                                visible: Boolean(changeRow.modelData.checked)
                                text: "✓"
                                // UI-review fix (2026-12-19): hardcoded
                                // "#ffffff" -> semantic token.
                                color: Theme.textOnAccent
                                font.pixelSize: Theme.fontSizeXS
                                font.bold: true
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: {
                                const key = String(changeRow.modelData.key || "")
                                const current = String(changeRow.modelData.current || "")
                                const suggested = String(changeRow.modelData.suggested || "")
                                if (current.length > 0)
                                    return key + "：" + current + " → " + suggested
                                return key + " → " + suggested
                            }
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeSM
                            font.bold: true
                            wrapMode: Text.Wrap
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: String(changeRow.modelData.reason || "").length > 0
                        text: String(changeRow.modelData.reason || "")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: changeRow.isApplied
                                 && String(changeRow.modelData.resultText || "").length > 0
                        text: String(changeRow.modelData.resultText || "")
                        color: Theme.statusSuccess
                        font.pixelSize: Theme.fontSizeXS
                        font.bold: true
                        wrapMode: Text.Wrap
                    }

                    Text {
                        Layout.fillWidth: true
                        // Applied flag false + non-empty result = failed apply.
                        visible: !changeRow.isApplied
                                 && String(changeRow.modelData.resultText || "").length > 0
                        text: String(changeRow.modelData.resultText || "")
                        color: Theme.statusError
                        font.pixelSize: Theme.fontSizeXS
                        font.bold: true
                        wrapMode: Text.Wrap
                    }
                }
            }
        }

        // Pending actions.
        RowLayout {
            visible: doctorCard.isPending
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            CxButton {
                objectName: "sliceDoctorApplyButton"
                text: doctorCard.checkedCount > 0
                      ? qsTranslate("ChatSidebar", "应用所选（%1）").arg(doctorCard.checkedCount)
                      : qsTranslate("ChatSidebar", "应用所选")
                cxStyle: CxButton.Style.Primary
                compact: true
                enabled: doctorCard.checkedCount > 0
                onClicked: if (doctorCard.aiVm)
                               doctorCard.aiVm.applyDoctorChanges(
                                   doctorCard.doctorId, doctorCard.checkedIndices)
            }

            CxButton {
                objectName: "sliceDoctorDismissButton"
                text: qsTranslate("ChatSidebar", "全部放弃")
                cxStyle: CxButton.Style.Secondary
                compact: true
                onClicked: if (doctorCard.aiVm)
                               doctorCard.aiVm.dismissDoctorChanges(doctorCard.doctorId)
            }

            Item { Layout.fillWidth: true }
        }

        // Applied actions: single-step undo of the whole confirmed batch.
        RowLayout {
            visible: doctorCard.canUndo
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            CxButton {
                objectName: "sliceDoctorUndoButton"
                text: qsTranslate("ChatSidebar", "撤销本次应用")
                cxStyle: CxButton.Style.Secondary
                compact: true
                onClicked: if (doctorCard.aiVm)
                               doctorCard.aiVm.undoDoctorChanges(
                                   doctorCard.doctorId)
            }

            Item { Layout.fillWidth: true }
        }

        // Resolved state line (in-place dataChanged patch).
        // UI-review fix (2026-12-19): "failed" (grey) and "partial" (green)
        // used success/neutral colours — failure reads as an error, a partial
        // batch as a warning, dismissal stays neutral.
        Text {
            visible: !doctorCard.isPending
            Layout.fillWidth: true
            text: doctorCard.stateLine()
            color: doctorCard.cardState === "failed"
                   ? Theme.statusError
                   : doctorCard.cardState === "partial"
                     ? Theme.statusWarning
                     : doctorCard.cardState === "applied"
                       ? Theme.statusSuccess
                       : Theme.textTertiary
            font.pixelSize: Theme.fontSizeSM
            font.bold: true
            wrapMode: Text.Wrap
        }
    }
}
