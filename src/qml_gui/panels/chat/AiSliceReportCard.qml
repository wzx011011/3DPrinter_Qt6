import QtQuick
import QtQuick.Layouts
import OWzx
pragma ComponentBehavior: Bound

// AiSliceReportCard.qml -- 切片医生 Before/After 报告卡 of the AI chat
// (instantiated ONLY for kind==="slice_report" rows, appended by
// SliceDoctorController). Fully OFFLINE: the sections render the
// deterministic pre-slice health check (SlicePreflight) and the post-slice
// G-code audit (GCodeProcessAudit) exactly as the modules reported them;
// nothing here is invented, and nothing is uploaded anywhere. The ONLY
// AI-backed action is the explicit "请 AI 分析" button, which sends the
// stored seed through the normal chat path (requestSliceReportAnalysis);
// it stays hidden while the assistant is unavailable so the offline report
// keeps working standalone (各入口可独立使用).
Rectangle {
    id: reportCard

    required property var entry

    // Shell-provided view model (sendMessage — the explicit "ask AI" action
    // rides the normal chat path).
    property var aiVm

    readonly property string reportId: String(entry.reportId || "")
    readonly property string plateLabel: String(entry.plateLabel || "")
    readonly property string source: String(entry.source || "")
    readonly property var before: entry.before || {}
    readonly property var after: entry.after || {}
    readonly property bool hasBefore: Boolean(before.available)
    readonly property bool hasAfter: Boolean(after.available)
    readonly property string failureNote: String(entry.failureNote || "")

    width: parent ? parent.width - Theme.spacingSM : 0
    implicitHeight: reportCol.implicitHeight + Theme.spacingMD * 2
    radius: Theme.radiusMD
    color: hasBlockingBefore ? Theme.bgErrorSubtle : Theme.bgCard
    border.width: 1
    border.color: hasBlockingBefore ? Theme.statusError : Theme.borderSubtle

    readonly property bool hasBlockingBefore: hasBefore
                                              && Boolean(before.hasBlocking)

    function severityColor(severity) {
        if (severity === "error" || severity === "violation")
            return Theme.statusError
        if (severity === "warning")
            return Theme.statusWarning
        if (severity === "advice" || severity === "pending")
            return Theme.statusInfo
        return Theme.textTertiary
    }

    // Stable finding ids are the localization keys; unknown ids fall back to
    // the module's English summary so nothing renders blank.
    function findingTitle(id, summary) {
        const localized = {
            "config.layer_height_invalid": qsTranslate("ChatSidebar", "层高无效"),
            "config.initial_layer_height_invalid": qsTranslate("ChatSidebar", "首层层高无效"),
            "config.nozzle_diameter_invalid": qsTranslate("ChatSidebar", "喷嘴直径无效"),
            "config.filament_diameter_invalid": qsTranslate("ChatSidebar", "耗材直径无效"),
            "config.filament_flow_ratio_nonpositive": qsTranslate("ChatSidebar", "耗材流速比非正"),
            "config.bridge_flow_nonpositive": qsTranslate("ChatSidebar", "桥接流速非正"),
            "config.internal_bridge_flow_nonpositive": qsTranslate("ChatSidebar", "内部桥接流速非正"),
            "config.layer_height_exceeds_nozzle": qsTranslate("ChatSidebar", "层高超过喷嘴直径"),
            "config.layer_height_outside_machine_limits": qsTranslate("ChatSidebar", "层高超出机型限值"),
            "config.line_width_below_layer_height": qsTranslate("ChatSidebar", "线宽低于层高"),
            "config.line_width_too_large": qsTranslate("ChatSidebar", "线宽过大"),
            "config.bridge_line_width_invalid": qsTranslate("ChatSidebar", "桥接线宽无效"),
            "flow.role_rate_exceeds_max_volumetric_speed": qsTranslate("ChatSidebar", "流量超过最大体积速度"),
            "flow.max_volumetric_speed_below_floor": qsTranslate("ChatSidebar", "最大体积速度过低"),
            "geometry.unsupported_overhang": qsTranslate("ChatSidebar", "存在未支撑悬垂"),
            "geometry.long_bridge": qsTranslate("ChatSidebar", "存在长桥接"),
            "geometry.thin_wall": qsTranslate("ChatSidebar", "存在薄壁"),
            "geometry.first_layer_footprint_small": qsTranslate("ChatSidebar", "首层接触面过小"),
            "geometry.tip_over_risk": qsTranslate("ChatSidebar", "存在倾倒风险"),
            "geometry.exceeds_printable_height": qsTranslate("ChatSidebar", "超出可打印高度"),
            "geometry.outside_printable_area": qsTranslate("ChatSidebar", "超出可打印区域"),
            "mesh.invalid_geometry": qsTranslate("ChatSidebar", "网格几何无效")
        }
        return localized[id] || summary
    }

    function metricsLine(metrics) {
        let parts = []
        for (let i = 0; i < metrics.length; ++i)
            parts.push(String(metrics[i].name || "") + "=" + String(metrics[i].value || ""))
        return parts.join("，")
    }

    ColumnLayout {
        id: reportCol
        anchors.fill: parent
        anchors.margins: Theme.spacingMD
        spacing: Theme.spacingSM

        Text {
            Layout.fillWidth: true
            text: qsTranslate("ChatSidebar", "切片医生 · 切前/切后报告")
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeMD
            font.bold: true
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            visible: reportCard.plateLabel.length > 0
            text: reportCard.plateLabel
                  + (reportCard.source === "manual"
                     ? qsTranslate("ChatSidebar", " · 手动体检")
                     : reportCard.source === "audit"
                       ? qsTranslate("ChatSidebar", " · 切后审计")
                       : qsTranslate("ChatSidebar", " · 切前体检"))
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeXS
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            visible: reportCard.failureNote.length > 0
            text: qsTranslate("ChatSidebar", "切片未完成：%1").arg(reportCard.failureNote)
            color: Theme.statusError
            font.pixelSize: Theme.fontSizeXS
            wrapMode: Text.Wrap
        }

        // ── 切前体检 section ─────────────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingXS

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSM

                Text {
                    text: qsTranslate("ChatSidebar", "切前体检")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                }

                Text {
                    visible: reportCard.hasBefore && Boolean(reportCard.before.stale)
                    text: qsTranslate("ChatSidebar", "已过期：")
                          + String(reportCard.before.staleReason || "")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    // UI-review fix (2026-12-19): unconstrained in a
                    // RowLayout — long stale reasons overflowed narrow hosts.
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    wrapMode: Text.Wrap
                }

                // 多盘任务中非当前盘的体检在完成事件后补测：如实标注，避免
                // 读者误以为体检先于切片执行。
                Text {
                    visible: reportCard.hasBefore
                             && Boolean(reportCard.before.backfilled)
                             && !Boolean(reportCard.before.stale)
                    text: qsTranslate("ChatSidebar",
                                      "本盘体检为切片完成后补测；若切片期间有改动，可能与本次切片不完全对应。")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    wrapMode: Text.Wrap
                }

                Item { Layout.fillWidth: true }
            }

            Text {
                Layout.fillWidth: true
                visible: reportCard.hasBefore
                text: reportCard.before.findings
                      && reportCard.before.findings.length > 0
                      ? qsTranslate("ChatSidebar",
                                    "错误 %1 · 警告 %2 · 建议 %3 · 待确认 %4")
                        .arg(Number(reportCard.before.errorCount || 0))
                        .arg(Number(reportCard.before.warningCount || 0))
                        .arg(Number(reportCard.before.adviceCount || 0))
                        .arg(Number(reportCard.before.unknownCount || 0))
                      : qsTranslate("ChatSidebar", "未发现风险项")
                color: reportCard.hasBlockingBefore ? Theme.statusError : Theme.textSecondary
                font.pixelSize: Theme.fontSizeXS
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: !reportCard.hasBefore
                text: qsTranslate("ChatSidebar", "本次未执行切前体检")
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSizeXS
                wrapMode: Text.Wrap
            }

            Repeater {
                model: reportCard.hasBefore ? (reportCard.before.findings || []) : []

                delegate: ColumnLayout {
                    id: beforeFinding
                    required property int index
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 1

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spacingXS

                        Rectangle {
                            Layout.preferredWidth: 6
                            Layout.preferredHeight: 6
                            radius: width / 2
                            Layout.alignment: Qt.AlignVCenter
                            color: reportCard.severityColor(
                                       String(beforeFinding.modelData.severity || ""))
                        }

                        Text {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: reportCard.findingTitle(
                                      String(beforeFinding.modelData.id || ""),
                                      String(beforeFinding.modelData.summary || ""))
                            color: reportCard.severityColor(
                                       String(beforeFinding.modelData.severity || ""))
                            font.pixelSize: Theme.fontSizeXS
                            font.bold: true
                            wrapMode: Text.Wrap
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.leftMargin: Theme.spacingSM + Theme.spacingMD
                        visible: String(beforeFinding.modelData.detail || "").length > 0
                        text: String(beforeFinding.modelData.detail || "")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.leftMargin: Theme.spacingSM + Theme.spacingMD
                        visible: beforeFinding.modelData.metrics
                                 && beforeFinding.modelData.metrics.length > 0
                        text: reportCard.metricsLine(beforeFinding.modelData.metrics || [])
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                    }
                }
            }
        }

        // ── 切后审计 section ─────────────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingXS

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSM

                Text {
                    text: qsTranslate("ChatSidebar", "切后审计")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                }

                Text {
                    visible: reportCard.hasAfter && Boolean(reportCard.after.stale)
                    text: qsTranslate("ChatSidebar", "已过期：")
                          + String(reportCard.after.staleReason || "")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    wrapMode: Text.Wrap
                }

                Item { Layout.fillWidth: true }
            }

            Text {
                Layout.fillWidth: true
                visible: reportCard.hasAfter
                text: reportCard.after.findings
                      && reportCard.after.findings.length > 0
                      ? qsTranslate("ChatSidebar",
                                    "违规 %1 · 待核实 %2 · 警告 %3 · 共 %4 层")
                        .arg(Number(reportCard.after.violationCount || 0))
                        .arg(Number(reportCard.after.pendingCount || 0))
                        .arg(Number(reportCard.after.warningCount || 0))
                        .arg(Number(reportCard.after.layerCount || 0))
                      : qsTranslate("ChatSidebar", "未发现异常项")
                color: Number(reportCard.after.violationCount || 0) > 0
                       ? Theme.statusError : Theme.textSecondary
                font.pixelSize: Theme.fontSizeXS
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: !reportCard.hasAfter
                text: qsTranslate("ChatSidebar", "本次未执行切后审计")
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSizeXS
                wrapMode: Text.Wrap
            }

            Repeater {
                model: reportCard.hasAfter ? (reportCard.after.findings || []) : []

                delegate: ColumnLayout {
                    id: afterFinding
                    required property int index
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 1

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spacingXS

                        Rectangle {
                            Layout.preferredWidth: 6
                            Layout.preferredHeight: 6
                            radius: width / 2
                            Layout.alignment: Qt.AlignVCenter
                            color: reportCard.severityColor(
                                       String(afterFinding.modelData.severity || ""))
                        }

                        Text {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: String(afterFinding.modelData.code || "")
                                  + (Number(afterFinding.modelData.line || 0) > 0
                                     ? qsTranslate("ChatSidebar", "（第 %1 行）")
                                       .arg(Number(afterFinding.modelData.line || 0))
                                     : "")
                            color: reportCard.severityColor(
                                       String(afterFinding.modelData.severity || ""))
                            font.pixelSize: Theme.fontSizeXS
                            font.bold: true
                            wrapMode: Text.Wrap
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.leftMargin: Theme.spacingSM + Theme.spacingMD
                        visible: String(afterFinding.modelData.message || "").length > 0
                        text: String(afterFinding.modelData.message || "")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                visible: reportCard.hasAfter
                         && Number(reportCard.after.findingTotal || 0)
                            > (reportCard.after.findings
                               ? reportCard.after.findings.length : 0)
                text: qsTranslate("ChatSidebar", "另有 %1 项发现未展示（按行号截断）。")
                    .arg(Number(reportCard.after.findingTotal || 0)
                         - (reportCard.after.findings
                            ? reportCard.after.findings.length : 0))
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSizeXS
                wrapMode: Text.Wrap
            }
        }

        // ── Actions: the only AI-backed path, explicitly user-initiated ──
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM
            visible: Boolean(reportCard.aiVm) && Boolean(reportCard.aiVm.available)

            CxButton {
                objectName: "sliceReportAskAiButton"
                text: qsTranslate("ChatSidebar", "请 AI 分析")
                cxStyle: CxButton.Style.Secondary
                compact: true
                onClicked: if (reportCard.aiVm)
                               reportCard.aiVm.sendMessage(
                                   String(reportCard.entry.aiPromptSeed || ""))
            }

            Item { Layout.fillWidth: true }
        }
    }
}
