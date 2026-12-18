import QtQuick
import QtQuick.Layouts
pragma ComponentBehavior: Bound
import QtWebEngine
import OWzx

// MonitorWebUiPanel.qml (feature/monitor-embedded-webui, worker AJ) — the
// embedded printer WebUI console view (Fluidd / Mainsail / Moonraker /
// OctoPrint / Creality …): one WebEngineView loading the validated
// http(s):// URL MonitorPage derives from the selected LAN device.
//
// This file is reached ONLY through MonitorPage's source-URL Loader (the
// exact ModelLibraryPanel pattern): `import QtWebEngine` lives here and
// nowhere else on the device page, so a build with OWZX_ENABLE_WEBENGINE=OFF,
// a run with OWZX_DISABLE_WEBENGINE=1, or a host without the WebEngine QML
// plugin merely fails this one Loader — MonitorPage itself, the offscreen
// CTest suite and every other page never parse this file and never load
// Chromium. MonitorPage covers those states with its honest fallback card
// (URL + 在外部浏览器中打开).
//
// API surface (driven by MonitorPage's typed `webUiPanel` accessor):
// - `targetUrl` is pre-validated by MonitorPage.sanitizeWebUiUrl (http/https
//   with a host only); re-assignment navigates the view.
// - reloadPage() / goBackPage() self-guard, so the chrome buttons can stay
//   enabled without probing Loader.item member state.
Rectangle {
    id: root

    /// http(s):// URL to load (MonitorPage.sanitizeWebUiUrl output).
    property string targetUrl: ""
    /// True between LoadStarted and the terminal Load(Succeeded|Failed).
    property bool pageLoading: false
    /// Last navigation failure description ("" = none); drives the honest
    /// in-panel failure strip instead of a silent blank view.
    property string loadErrorText: ""

    /// True when the view can navigate back (chrome 后退 button state).
    readonly property bool canGoBack: webView.canGoBack

    /// Point (or re-point) the view at targetUrl. Explicit method rather
    /// than a `url:` binding: in-page link clicks write webView.url directly
    /// and would break a binding, while address-bar changes must still
    /// navigate. Re-navigates only when the string actually differs. The
    /// empty string never touches the view: the item's Component.onCompleted
    /// fires before Loader.onLoaded assigns targetUrl, and an empty url
    /// assignment would needlessly kick off a blank navigation.
    function navigateTo(url) {
        loadErrorText = ""
        var target = String(url)
        if (target === "")
            return
        if (target !== webView.url.toString())
            webView.url = target
    }
    function reloadPage() {
        webView.reload()
    }
    function goBackPage() {
        if (webView.canGoBack)
            webView.goBack()
    }

    onTargetUrlChanged: navigateTo(targetUrl)
    Component.onCompleted: navigateTo(targetUrl)

    color: Theme.bgSurface

    WebEngineView {
        id: webView
        anchors.fill: parent
        backgroundColor: Theme.bgSurface
        settings.focusOnNavigationEnabled: true

        onLoadingChanged: function (loadRequest) {
            root.pageLoading =
                loadRequest.status === WebEngineView.LoadStartedStatus
            if (loadRequest.status === WebEngineView.LoadFailedStatus) {
                // LAN printers routinely answer slowly or drop requests
                // (sleeping display, captive DNS) — surface the failure
                // instead of a blank view; 刷新 and the address bar above
                // stay usable.
                root.loadErrorText = loadRequest.errorString
            } else if (loadRequest.status === WebEngineView.LoadSucceededStatus) {
                root.loadErrorText = ""
            }
        }

        // Same gate shape as ModelLibraryPanel's navigation policy: only
        // http(s) navigations are accepted inside the console view, matching
        // the address-bar scheme rule; everything else (file:, javascript:,
        // app-scheme links the page may emit) is ignored.
        onNavigationRequested: function (request) {
            const s = String(request.url).toLowerCase()
            if (s.startsWith("http://") || s.startsWith("https://"))
                request.action = WebEngineView.AcceptRequest
            else
                request.action = WebEngineView.IgnoreRequest
        }
    }

    // ── Honest failure strip (LoadFailedStatus) — never a fake page ──
    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width - Theme.spacingXXL * 2, 420)
        spacing: Theme.spacingMD
        visible: root.loadErrorText !== ""

        Text {
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("页面加载失败")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeLG
            font.bold: true
        }
        Text {
            Layout.fillWidth: true
            text: root.loadErrorText
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
        }
    }
}
