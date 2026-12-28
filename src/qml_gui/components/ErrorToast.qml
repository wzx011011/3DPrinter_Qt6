import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import OWzx

// Stacked notification toasts (Phase 240 NOTI-01, upstream NotificationManager
// render_notifications -- every live notification is visible simultaneously,
// importance ordered: errors at the top, progress at the bottom).
//
// Geometry follows the upstream ImGui windows 1:1 at scale 1
// (NotificationManager.cpp):
//   - docked at the canvas bottom-right corner, right/bottom margin 10px
//     (render :297-299 win_pos = cnv - right_gap / - m_top_y, pivot 1.0;
//     GLCanvas3D.cpp:2227-2228 SLIDER_DEFAULT_RIGHT_MARGIN/BOTTOM_MARGIN = 10)
//   - window width fixed at 25x line height = 450px (count_spaces :498
//     m_window_width = m_line_height * 25; ImGuiWrapper.hpp:59 font 18)
//   - window height derived from the wrapped line count:
//     (multiline ? max(lines,2) : 2) * line_height + 1 * line_height
//     (set_next_window_size :612-618); default multiline collapses to 2 lines
//     behind a "More" link only when lines > 6 (init :603-605)
//   - window radius 4 (ensure_ui_inited :185), border radius/4 = 1 (:247)
//   - 8px full-height rounded color bar on the left edge, no icon glyph
//     (bbl_render_left_sign :956-970; render_left_sign :972-987 is commented
//     out upstream); text is indented by 1 line height (:483)
//   - close button on every notification (render :339 calls
//     render_close_button unconditionally), X at width - 2.75*line_height
//     plus a full-height invisible click strip 2.125*line_height wide
//     (render_close_button :830-875)
//   - long text wraps at window_width - window_width_offset (:501-592);
//     collapsed entries render 2 lines + clickable "More" (render_text
//     :723-724), expanded entries with > 3 lines get a minimize button
//     (render :336-338, render_minimize_button :988-1018)
//   - error (severity 3) / serious warning (severity 4) use the block
//     notification form bbl_render_block_notification :359-447: solid
//     m_ErrorColor / m_WarnColor fill, forced white text, BlockNotifErrorIcon
//     at line_height/3 (:943-954), dedicated 2x-glyph close button at
//     width - 2*line_height (:877-933); no left bar, no minimize
//   - entries stack bottom-up with GAP_WIDTH = 10 (:33, render_notifications
//     :3145/:3152)
//
// Severity levels (aligns with upstream NotificationLevel):
//   0=info(green), 1=success(green), 2=warning(amber), 3=error(red block),
//   4=seriousWarning(amber block), 5=hint(blue), 6/7=printInfo(purple),
//   8/9=progress(blue)
// U1 severity contract: 1 (Backend.notiSuccess) is RESERVED for genuine
// successes (slice/export finished). Failure paths must pass Backend.notiWarning
// (2) or Backend.notiError (3) from QML (never bare integers) — posting
// notiSuccess renders a green success toast, while ErrorBanner gates on
// Backend.lastErrorSeverity === Backend.notiWarning (2).
// Persistent mode: doesn't auto-dismiss, shows progress bar and/or confirm buttons
// Specialized types: hint navigation, slicing progress, export/preview buttons
// Duplicate compression: repeatCount >= 2 renders an "xN" escalation badge
// (upstream UpdatedItemsInfoNotification counter).
// U12 copyable details: warning/error/serious-warning entries (severity 2/3/4
// -- the U1 contract reserves 1 for genuine successes, so every failure path
// lands here) carry a "复制详情" button that puts "title\nmessage" on the
// system clipboard, so the text can be pasted into a bug report. QML has no
// clipboard singleton and the entry model is QML-owned, so the bridge is a
// hidden read-only TextEdit whose copy() routes to
// QGuiApplication::clipboard() (same thread; the clipboard owns its copy
// after the helper is cleared).
// Hypertext: entries may carry a trailing clickable link (upstream
// NotificationData.hypertext rendered by render_hypertext :734-753).
// X2 (audit 2026-10-10 ④): this file hosts the CANONICAL implementation of
// the upstream notification-window contract (maximumLineCount collapse +
// "More" expander + minimize/close svg glyphs) that ErrorBanner and
// NotificationCenter now share; the in-toast action chips are system
// CxButtons instead of hand-drawn Rectangle+MouseArea copies. U12 (复制详情)
// and the U1 severity semantics are preserved verbatim.
Item {
    id: root

    // The visible stack, most important first (index 0 renders at the top,
    // matching upstream ErrorNotificationLevel at the "Top most position").
    readonly property var stack: Backend.notificationStack
    readonly property bool shouldShow: stack.length > 0
    visible: shouldShow
    // UI-review-helium P0: dynamic avoidance for the surfaces this stack used
    // to cover. rightClearWidth is the AI chat sidebar width (main.qml feeds
    // the same value GLToolbars/CadBuildTimelineBar already clear);
    // bottomClearHeight raises the stack above the page's bottom-right chrome
    // (Preview move bar + layer-rail badges, Assemble control bar / info box)
    // instead of floating over them. 0 = dock to the raw canvas corner
    // (upstream SLIDER_DEFAULT_RIGHT_MARGIN / BOTTOM_MARGIN = 10).
    property real leftClearWidth: 0
    property real topClearHeight: 88
    property real rightClearWidth: 0
    property real bottomClearHeight: 0
    // Docked bottom-right (upstream canvas bottom-right corner), 10px
    // right/bottom margins plus the injected clearances.
    anchors.bottom: parent.bottom
    anchors.right: parent.right
    anchors.rightMargin: Theme.insetMD + rightClearWidth
    anchors.bottomMargin: Theme.insetMD + bottomClearHeight
    // Follow moving controls synchronously during page and sidebar changes.
    width: Math.min(450, Math.max(0, parent.width - anchors.rightMargin - leftClearWidth - Theme.insetMD))
    height: Math.min(toastColumn.implicitHeight, Math.max(0, parent.height - anchors.bottomMargin - topClearHeight))
    z: 200

    // U12: system-clipboard bridge for the copy-details buttons. QML exposes
    // no clipboard API; a hidden read-only TextEdit reaches the real
    // QGuiApplication clipboard through TextEdit.copy() (selection-based, so
    // select-all first; clearing afterwards does not retract the clipboard
    // content).
    TextEdit {
        id: clipboardHelper
        visible: false
        width: 0
        height: 0
        readOnly: true
    }
    function copyTextToClipboard(text) {
        clipboardHelper.text = text
        if (text !== "") {
            clipboardHelper.selectAll()
            clipboardHelper.copy()
        }
        clipboardHelper.text = ""
        clipboardHelper.deselect()
    }

    // One delegate per stacked notification. Each entry owns its own
    // auto-dismiss timer and dismisses ONLY itself via
    // Backend.dismissNotificationById(id) (upstream PopNotification::close()).
    component ToastEntry: Item {
        id: entry

        required property var modelData
        required property int index

        readonly property int sev: modelData.severity !== undefined ? modelData.severity : 0
        readonly property int entryId: modelData.id !== undefined ? modelData.id : 0
        readonly property int notiType: modelData.type !== undefined ? modelData.type : 0
        readonly property bool isPersistent: modelData.persistent === true
        readonly property bool hasProgress: modelData.hasProgress === true
        // U3: Backend.cancellable entries carry the progress-cancel button
        // (upstream SlicingProgressNotification SP_PROGRESS "has cancel
        // button", SlicingProgressNotification.hpp:18 + ProgressBarNotification
        // "Progress bar with cancel button", NotificationManager.hpp:107).
        // Click routes to Backend.cancelNotificationAction(id), which
        // dispatches to SliceService::cancelSlice/cancelExport or
        // ProjectService::cancelLoad by entry type.
        readonly property bool cancellable: modelData.cancellable === true
        readonly property int progressValue: modelData.progressValue !== undefined ? modelData.progressValue : 0
        readonly property int repeatCount: modelData.repeatCount !== undefined ? modelData.repeatCount : 1
        readonly property bool isHint: entry.notiType === 10 // NotiTypeDidYouKnowHint
        readonly property bool isSlicingComplete: entry.notiType === 2 && !entry.hasProgress
        readonly property bool requiresConfirm: modelData.requiresConfirm === true
        readonly property bool showExportBtn: modelData.showExportButton === true
        readonly property bool showPreviewBtn: modelData.showPreviewButton === true
        readonly property string hypertext: modelData.hypertext !== undefined ? modelData.hypertext : ""
        // Block notification form: upstream routes Error + SeriousWarning
        // levels to bbl_render_block_notification (render_notifications
        // :3142-3143).
        readonly property bool isBlock: entry.sev === 3 || entry.sev === 4
        // U12: warning/error/serious-warning entries offer "复制详情" (see the
        // root header comment). Progress/hint/success entries churn or carry
        // nothing worth reporting, so they stay button-free.
        readonly property bool canCopyDetails: entry.sev === 2 || entry.sev === 3 || entry.sev === 4
        // Copied text: title (if any) above the message, newline-joined --
        // paste-ready for a bug report without UI noise.
        readonly property string detailText: {
            const t = modelData.title !== undefined ? modelData.title : ""
            const m = modelData.message !== undefined ? modelData.message : ""
            return t !== "" ? t + "\n" + m : m
        }
        // Transient "已复制" acknowledgement on the copy button itself.
        property bool copyAcknowledged: false

        // -- Upstream window geometry (scale 1) ----------------------------
        // Line height = ImGui font size (ImGuiWrapper.hpp:59 m_font_size 18).
        readonly property int lineHeight: 18
        // The shell caps the width at 25 line heights and clears adjacent panels.
        readonly property int windowWidth: Math.floor(root.width)
        // m_left_indentation (:483 regular, :489-490 block = 32 + line height).
        readonly property int leftIndentation: entry.isBlock ? 32 + entry.lineHeight : entry.lineHeight
        // m_window_width_offset (:495-497 regular, :492-493 block = 90).
        readonly property int windowWidthOffset: entry.isBlock ? 90 : entry.lineHeight * 4
        readonly property int textAreaWidth: Math.max(1, entry.windowWidth - entry.windowWidthOffset)
        readonly property int messageWidth: Math.max(1, textAreaWidth - (repeatCount > 1 ? 32 : 0))
        // Keep preview warnings compact until explicitly expanded. Blocking
        // errors retain the full upstream presentation.
        property bool multiline: fullLineCount <= 6
                                 && !(Backend.currentPage === Backend.tpPreview
                                      && sev === 2 && fullLineCount > 3)
        readonly property int fullLineCount: measureLabel.lineCount
        // Completion already has an action row below its message.
        readonly property int lineRows: entry.multiline
            ? Math.max(entry.fullLineCount, entry.isSlicingComplete ? 1 : 2) : 2
        // Minimize button: multiline AND more than 3 lines (render :336-338).
        // Block notifications never get one (commented out upstream :431-434).
        readonly property bool minimizeVisible: !entry.isBlock && entry.multiline && entry.fullLineCount > 3

        width: entry.windowWidth
        // Include the actual translated title, buttons, spacing and any link.
        height: content.implicitHeight + 2 * Theme.insetMD

        // -- Colors --------------------------------------------------------
        // m_CurrentColor (use_bbl_theme :224-234): error -> m_ErrorColor,
        // warning -> m_WarnColor, otherwise m_NormalColor (info green, kept
        // as the OWzx brand accent). Surfaces stay on the current neutral
        // gray tokens; the block form fills with the semantic color itself.
        readonly property color currentColor: sev === 3 ? Theme.statusError
                                             : sev === 4 || sev === 2 ? Theme.statusWarning
                                             : sev === 5 || sev === 8 || sev === 9 ? Theme.statusInfo
                                             : sev === 6 || sev === 7 ? Theme.textTertiary
                                             : Theme.accent
        // Block notifications (sev=3 error / sev=4 serious warning) carry
        // white text (Theme.textOnAccent); darken their solid fill onto the
        // existing Theme palette so text meets >= 4.5:1 in both themes (the
        // dark-mode amber #e8a23a previously dropped to 2.17:1 with white text).
        readonly property color blockBgColor: sev === 3
                                             ? Theme.statusErrorDark
                                             : Theme.blend(entry.currentColor, Theme.chromeSurface, Theme.isDark ? 0.45 : 0.25)
        readonly property color bgColor: entry.isBlock ? entry.blockBgColor
                                        : sev === 2 ? Theme.bgWarningSubtle
                                        : sev === 8 || sev === 9 ? Theme.bgTooltip
                                        // UI-review-helium P0: the floating surface keeps its
                                        // token hue but drops to ~3% transparency -- the historic
                                        // 87-90% alpha let the G-code text underneath bleed through
                                        // and made the toast unreadable (plate-a.png).
                                        : Theme.tint(Theme.bgFloating, 0.97)
        // Block notifications force white text (push Text {1,1,1,1} :420).
        // Non-block body uses textPrimary (content token): chromeText follows
        // the TOP CHROME (white since the kLight recalibration) and went
        // invisible on the pale hint/warning toasts in light mode
        // (2026-10-27 user catch on the 你知道吗 tips card).
        readonly property color textColor: entry.isBlock ? Theme.textOnAccent : Theme.textPrimary
        // Blend non-block semantic title and link colors toward textPrimary so
        // warm terracotta/amber/info titles keep their semantic tint while
        // exceeding WCAG AA (>= 4.5:1) on both light (#faf8f5/#fbf1df) and
        // dark (#282623/#3d301d) toast surfaces.
        readonly property color titleColor: entry.isBlock
                                           ? entry.textColor
                                           : Theme.blend(entry.currentColor, Theme.textPrimary, 0.45)
        readonly property color linkColor: entry.isBlock
                                          ? entry.textColor
                                          : Theme.blend(Theme.accent, Theme.textPrimary, 0.45)
        // Auto-dismiss uses user preference (in seconds)
        readonly property int autoDismissMs: Backend.autoDismissSec * 1000

        Component.onCompleted: {
            slideAnim.restart()
            if (!entry.isPersistent)
                hideTimer.restart()
        }

        // In-place updates (e.g. slicing progress -> slicing complete) flip
        // the persistent flag on a LIVE delegate: stop the auto-dismiss
        // timer so persistent entries stay until closed (upstream
        // SlicingProgressNotification has no fade-out).
        onIsPersistentChanged: {
            if (entry.isPersistent)
                hideTimer.stop()
            else
                hideTimer.restart()
        }

        Timer {
            id: hideTimer
            interval: entry.autoDismissMs
            onTriggered: Backend.dismissNotificationById(entry.entryId)
        }

        // U12: resets the copy button label after the "已复制" acknowledgement.
        Timer {
            id: copyAckTimer
            interval: 1500
            onTriggered: entry.copyAcknowledged = false
        }

        NumberAnimation on opacity { id: slideAnim; to: 1; from: 0; duration: Theme.motionNormal; easing.type: Theme.easingStandard }

        // Offscreen measuring label: full wrapped line count at the upstream
        // text width (count_lines :501-592). The visible label truncates when
        // collapsed, so it cannot report the full count itself.
        Text {
            id: measureLabel
            visible: false
            width: entry.messageWidth
            text: entry.modelData.message !== undefined ? entry.modelData.message : ""
            font.pixelSize: Theme.fontSizeMD
            lineHeight: entry.lineHeight
            lineHeightMode: Text.FixedHeight
            wrapMode: Text.Wrap
        }

        // Window body: radius 4 (:185), 1px border = radius/4 (:247) in the
        // current color (light-mode bbl_theme push :237); the block form
        // borders with its own fill color (invisible, as upstream :408-418).
        Rectangle {
            id: body
            objectName: "toastBody"
            anchors.fill: parent
            radius: Theme.radiusSM
            color: entry.bgColor
            border.color: entry.isBlock ? entry.bgColor : entry.currentColor
            border.width: 1

            // Hover pause: pause auto-dismiss while mouse is inside (aligns
            // with upstream hover behavior pausing all countdowns)
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                onEntered: { if (!entry.isPersistent && hideTimer.running) hideTimer.stop() }
                onExited: { if (!entry.isPersistent) { hideTimer.interval = 2000; hideTimer.restart() } }
            }

            // -- Left edge color bar (regular notifications only) ---------
            // bbl_render_left_sign :956-970: full-height rounded bar, width
            // 2 * m_WindowRadius = 8px, drawn at left edge + border size, in
            // m_CurrentColor; second square rect covers the right half of the
            // bar (upstream draws rounded + square AddRectFilled pairs).
            // No icon glyph: upstream render_left_sign is fully commented out.
            Rectangle {
                visible: !entry.isBlock
                x: 1
                y: 1
                width: 8
                height: parent.height - 2
                radius: Theme.radiusSM
                color: entry.currentColor
            }
            Rectangle {
                visible: !entry.isBlock
                x: 5
                y: 1
                width: 4
                height: parent.height - 2
                color: entry.currentColor
            }

            // -- Content column (text starts at m_left_indentation, wraps at
            // window_width - m_window_width_offset) -------------------------
            Column {
                id: content
                x: entry.leftIndentation
                width: entry.textAreaWidth
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacingXXS

                // Optional title
                Text {
                    id: titleLabel
                    objectName: "toastTitle"
                    visible: entry.modelData.title !== undefined && entry.modelData.title !== ""
                    text: entry.modelData.title !== undefined ? entry.modelData.title : ""
                    color: entry.titleColor
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    elide: Text.ElideRight
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                }

                // Message area: lineRows * line_height tall (+ one reserved
                // row when a hypertext link rides along, since QML Text
                // cannot place a link inline after a wrapped block the way
                // render_hypertext does).
                Item {
                    id: messageArea
                    width: parent.width
                    height: entry.lineRows * entry.lineHeight
                            + (entry.hypertext !== "" ? entry.lineHeight : 0)

                    Text {
                        id: messageLabel
                        objectName: "toastMessage"
                        text: entry.modelData.message !== undefined ? entry.modelData.message : ""
                        color: entry.textColor
                        font.pixelSize: Theme.fontSizeMD
                        lineHeight: entry.lineHeight
                        lineHeightMode: Text.FixedHeight
                        wrapMode: Text.Wrap
                        // Collapsed: exactly 2 rendered lines, second trimmed
                        // with an ellipsis and the width reserved for "More"
                        // (upstream trims line 2 until "..More" fits, render_
                        // text :708-711). Expanded: everything shows.
                        maximumLineCount: entry.multiline ? 1000 : 2
                        elide: Text.ElideRight
                        width: entry.multiline
                               ? entry.messageWidth
                               : Math.max(1, entry.messageWidth - moreLink.width - 4)
                    }

                    // "More" expander: collapsed AND more than 2 lines
                    // (render_text :723-724, render_hypertext more=true).
                    // Click re-expands to multiline and the window re-sizes.
                    Text {
                        id: moreLink
                        objectName: visible ? "toastShowDetails" : ""
                        visible: !entry.multiline && entry.fullLineCount > 2
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: entry.lineHeight
                        verticalAlignment: Text.AlignVCenter
                        text: qsTr("更多")
                        color: entry.linkColor
                        font.pixelSize: Theme.fontSizeMD
                        font.bold: true
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: entry.multiline = true
                        }
                    }

                    // Hypertext link (upstream NotificationData.hypertext,
                    // render_hypertext :734-753; mutually exclusive with
                    // "More" there). Click routes through the Backend, which
                    // acknowledges + closes the entry (PopNotification::
                    // on_text_click -> close()).
                    Text {
                        visible: !moreLink.visible && entry.hypertext !== ""
                        anchors.left: parent.left
                        anchors.bottom: parent.bottom
                        height: entry.lineHeight
                        verticalAlignment: Text.AlignVCenter
                        text: entry.hypertext
                        color: entry.linkColor
                        font.pixelSize: Theme.fontSizeMD
                        elide: Text.ElideRight
                        width: parent.width
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: Backend.activateNotificationHypertext(entry.entryId)
                        }
                    }

                    // Duplicate compression / escalation counter (upstream
                    // UpdatedItemsInfoNotification xN badge), pinned to the
                    // first text line's band.
                    Rectangle {
                        visible: entry.repeatCount > 1
                        anchors.top: parent.top
                        anchors.right: parent.right
                        width: 24
                        height: entry.lineHeight
                        radius: Theme.radiusLG
                        color: entry.currentColor

                        Text {
                            anchors.centerIn: parent
                            text: "×" + entry.repeatCount
                            color: Theme.textOnAccent
                            font.pixelSize: Theme.fontSizeXS
                            font.bold: true
                        }
                    }
                }

                // Progress bar (slice-6, upstream SlicingProgressNotification.cpp:
                // 366-390 render_bar -- 4px bar, light-gray #d9d9d9 track,
                // teal-fill semantics carried by the brand green, percentage
                // text with 2 decimals below the bar's left edge).
                Rectangle {
                    visible: entry.hasProgress
                    width: parent.width
                    height: 4
                    radius: 0
                    color: Theme.textSecondary

                    Rectangle {
                        width: parent.width * (entry.progressValue / 100.0)
                        height: parent.height
                        radius: 0
                        color: Theme.accent
                        Behavior on width { NumberAnimation { duration: Theme.motionNormal } }
                    }

                    Text {
                        anchors.top: parent.bottom
                        anchors.topMargin: 2
                        anchors.left: parent.left
                        text: entry.progressValue.toFixed(2) + "%"
                        color: entry.textColor
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                    }
                }

                // Progress cancel button (U3, upstream render_cancel_button,
                // SlicingProgressNotification.cpp:436-465: click ->
                // on_cancel_button -> m_cancel_callback). Backend maps the
                // entry type to the owning service's cancel flag
                // (slice / export / 3MF import); the service reports the
                // terminal state through its own signal, which retires the
                // toast.
                // X2: the former hand-drawn chip is a system CxButton (Chip
                // style, X2 batch 1).
                Row {
                    visible: entry.cancellable
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: 8

                    CxButton {
                        text: qsTr("取消")
                        compact: true
                        cxStyle: CxButton.Style.Chip
                        onClicked: Backend.cancelNotificationAction(entry.entryId)
                    }
                }

                // Hint navigation buttons (aligns with upstream HintNotification next/prev arrows)
                // X2: hand-drawn glyph chips are system CxButtons (Chip/Ghost).
                Flow {
                    visible: entry.isHint
                    width: parent.width
                    spacing: 6

                    // Prev hint
                    CxButton {
                        text: "<"
                        compact: true
                        cxStyle: CxButton.Style.Chip
                        onClicked: Backend.prevHint()
                    }

                    // Hint index
                    Text {
                        id: hintCounter
                        text: Backend.dailyTipIndex >= 0
                              ? (Backend.dailyTipIndex + 1) + "/" + Backend.dailyTipCount : ""
                        color: entry.isBlock ? entry.textColor : Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                    }

                    // Next hint
                    CxButton {
                        text: ">"
                        compact: true
                        cxStyle: CxButton.Style.Chip
                        onClicked: Backend.nextHint()
                    }

                    // Documentation link button (aligns with upstream HintNotification documentation button)
                    CxButton {
                        visible: Backend.dailyTipHasDocumentation
                        text: qsTr("文档")
                        compact: true
                        cxStyle: CxButton.Style.Chip
                        onClicked: Backend.openHintDocumentation()
                    }

                    // Don't show again
                    CxButton {
                        text: qsTr("不再提示")
                        compact: true
                        cxStyle: CxButton.Style.Ghost
                        onClicked: {
                            Backend.dismissNotificationById(entry.entryId)
                            Backend.setHintsEnabled(false)
                        }
                    }
                }

                // Slicing completion buttons (aligns with upstream SlicingProgressNotification export/preview)
                // X2: hand-drawn chips are system CxButtons.
                Flow {
                    id: sliceActions
                    visible: entry.isSlicingComplete
                    width: parent.width
                    spacing: 8
                    // A preceding warning can push the completion actions below
                    // the clipped preview area. Reveal them after layout, without
                    // binding contentY or fighting manual scrolling.
                    function reveal() {
                        if (!visible || height <= 0 || toastScroll.height <= 0 || toastScroll.moving
                                || toastScroll.manuallyScrolled)
                            return
                        const bottom = mapToItem(toastScroll.contentItem, 0, height).y
                        const top = bottom - height
                        const maxY = Math.max(0, toastScroll.contentHeight - toastScroll.height)
                        if (bottom > toastScroll.contentY + toastScroll.height)
                            toastScroll.contentY = Math.min(maxY, bottom - toastScroll.height)
                        else if (top < toastScroll.contentY)
                            toastScroll.contentY = Math.max(0, top)
                    }
                    onVisibleChanged: if (visible) Qt.callLater(reveal)
                    onHeightChanged: if (visible) Qt.callLater(reveal)
                    Connections {
                        target: toastScroll
                        enabled: sliceActions.visible
                        function onHeightChanged() { Qt.callLater(sliceActions.reveal) }
                        function onContentHeightChanged() { Qt.callLater(sliceActions.reveal) }
                    }

                    // Preview button
                    CxButton {
                        objectName: entry.showPreviewBtn ? "sliceToastPreview" : ""
                        visible: entry.showPreviewBtn
                        text: qsTr("预览")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: {
                            Backend.dismissNotificationById(entry.entryId)
                            Backend.requestSelectTab(Backend.tpPreview)
                        }
                    }

                    // Export button
                    CxButton {
                        objectName: entry.showExportBtn ? "sliceToastExport" : ""
                        visible: entry.showExportBtn
                        text: qsTr("导出")
                        compact: true
                        cxStyle: CxButton.Style.Primary
                        onClicked: {
                            Backend.dismissNotificationById(entry.entryId)
                            Backend.exportGCodeRequested()
                        }
                    }

                    // Dismiss
                    CxButton {
                        text: qsTr("关闭")
                        compact: true
                        cxStyle: CxButton.Style.Chip
                        onClicked: Backend.dismissNotificationById(entry.entryId)
                    }
                }

                // Confirm/Cancel buttons (aligns with upstream notification_manager confirm dialog)
                // X2: hand-drawn chips are system CxButtons.
                Flow {
                    visible: entry.requiresConfirm
                    width: parent.width
                    spacing: 8

                    CxButton {
                        text: qsTr("取消")
                        compact: true
                        cxStyle: CxButton.Style.Chip
                        onClicked: Backend.cancelNotificationById(entry.entryId)
                    }
                    CxButton {
                        text: qsTr("确认")
                        compact: true
                        cxStyle: CxButton.Style.Primary
                        onClicked: Backend.confirmNotificationById(entry.entryId)
                    }
                }

                // Copy-details button (U12): puts the entry's title + message
                // on the system clipboard so failure text can be pasted into
                // a bug report. X2: the hand-drawn chip becomes a system
                // CxButton; the transient 已复制 acknowledgement is preserved.
                Row {
                    visible: entry.canCopyDetails
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: 8

                    CxButton {
                        text: entry.copyAcknowledged ? qsTr("已复制") : qsTr("复制详情")
                        compact: true
                        cxStyle: CxButton.Style.Chip
                        onClicked: {
                            root.copyTextToClipboard(entry.detailText)
                            entry.copyAcknowledged = true
                            copyAckTimer.restart()
                        }
                    }
                }
            }

            // -- Minimize button (regular form, multiline > 3 lines) -------
            // render_minimize_button :988-1018: glyph button at
            // width - 1.8 * line_height, height - button - 5; click collapses
            // back to 2 lines + "More".
            Image {
                visible: entry.minimizeVisible
                // Theme-matched glyph pair: dark stroke on the pale light-mode
                // surface, light stroke on the dark-mode glass (the hardcoded
                // non-dark pair went near-invisible on dark toasts).
                readonly property string minimizeBase: Theme.isDark
                    ? "qrc:/qml/assets/icons/notification_minimalize_dark.svg"
                    : "qrc:/qml/assets/icons/notification_minimalize.svg"
                readonly property string minimizeHover: Theme.isDark
                    ? "qrc:/qml/assets/icons/notification_minimalize_hover_dark.svg"
                    : "qrc:/qml/assets/icons/notification_minimalize_hover.svg"
                source: minimizeMA.containsMouse ? minimizeHover : minimizeBase
                width: 22
                height: 22
                x: entry.windowWidth - entry.lineHeight * 1.8
                y: entry.height - height - 5

                MouseArea {
                    id: minimizeMA
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: entry.multiline = false
                }
            }

            // -- Close button, every notification (render :339) ------------
            // Block form: dedicated 2x-glyph button at width - 2*line_height,
            // vertically centered (bbl_render_block_notif_buttons :877-933).
            Image {
                visible: entry.isBlock
                // Block form sits on the solid severity fill (white text both
                // themes), so its dedicated glyph keeps the dark-box/light-line
                // pair that reads on the saturated error/warning fill.
                source: blockCloseMA.containsMouse
                        ? "qrc:/qml/assets/icons/block_notification_close_hover.svg"
                        : "qrc:/qml/assets/icons/block_notification_close.svg"
                width: 36
                height: 36
                x: entry.windowWidth - entry.lineHeight * 2
                y: entry.height / 2 - height / 2

                MouseArea {
                    id: blockCloseMA
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: Backend.dismissNotificationById(entry.entryId)
                }
            }

            // Regular form: X glyph at width - 2.75 * line_height, vertically
            // centered (top row when the minimize button occupies it,
            // render_close_button :856-863), hover swaps the glyph.
            Image {
                visible: !entry.isBlock
                // Same theme-matched pair as the minimize glyph above.
                readonly property string closeBase: Theme.isDark
                    ? "qrc:/qml/assets/icons/notification_close_dark.svg"
                    : "qrc:/qml/assets/icons/notification_close.svg"
                readonly property string closeHover: Theme.isDark
                    ? "qrc:/qml/assets/icons/notification_close_hover_dark.svg"
                    : "qrc:/qml/assets/icons/notification_close_hover.svg"
                source: (closeMA.containsMouse || closeStrip.containsMouse)
                        ? closeHover : closeBase
                width: 22
                height: 22
                x: entry.windowWidth - entry.lineHeight * 2.75
                y: entry.minimizeVisible ? 0 : entry.height / 2 - height

                MouseArea {
                    id: closeMA
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: Backend.dismissNotificationById(entry.entryId)
                }
            }

            // Invisible full-height click strip right of the X, 2.125 *
            // line_height wide (render_close_button :868-874); shrinks by
            // 2 line heights when the minimize button is visible.
            MouseArea {
                id: closeStrip
                visible: !entry.isBlock
                x: entry.windowWidth - entry.lineHeight * 2.35
                y: 0
                width: entry.lineHeight * 2.125
                height: entry.minimizeVisible ? entry.height - entry.lineHeight * 2 : entry.height
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: Backend.dismissNotificationById(entry.entryId)
            }
        }
    }

    Flickable {
        id: toastScroll
        objectName: "toastScrollViewport"
        // A resize or another notification must not scroll past a warning
        // the user deliberately chose to read.
        property bool manuallyScrolled: false
        onMovementStarted: manuallyScrolled = true
        onVisibleChanged: if (!visible) manuallyScrolled = false
        onInteractiveChanged: if (!interactive) manuallyScrolled = false
        anchors.fill: parent
        contentWidth: width
        contentHeight: toastColumn.implicitHeight
        clip: true
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}

        Column {
            id: toastColumn
            width: parent.width
            spacing: Theme.spacingMD

            Repeater {
                model: root.stack
                delegate: ToastEntry {}
            }
        }
    }
}
