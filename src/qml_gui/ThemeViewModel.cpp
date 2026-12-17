#include "core/util/UiSettings.h"
#include "ThemeViewModel.h"
#include "BackendContext.h"

#include <QFileInfo>

#include "core/rendering/SceneRenderStore.h"
#include "core/services/DeviceServiceMock.h"
#include "core/services/MoonrakerDeviceService.h"
#include "core/services/NetworkService.h"
#include "core/services/CameraService.h"
#include "core/services/PrintHost/PrintHostCapabilities.h" // 5.2 Print Host batch A
#include <QSettings>
#include <QUuid>

#include <QSettings>

#include "core/services/CloudServiceMock.h"
#include "core/services/CrealityAuthService.h"
#include "core/services/CrealityCloudService.h"
#include "core/services/CrealityCloudConfig.h"
#include "core/services/ModelLibraryBridge.h"
#include "core/services/ModelDownloadService.h"
#include "core/services/CalibrationService.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/services/StepMeshPrompt.h"
#include "core/services/PluginService.h"
#include "core/services/SliceService.h"
#include "core/services/UndoRedoManager.h"
#include "core/services/AppSettingsService.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/MonitorViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"
#include "core/viewmodels/HomeViewModel.h"
#include "core/viewmodels/SettingsViewModel.h"
#include "core/viewmodels/ProjectViewModel.h"
#include "core/viewmodels/CalibrationViewModel.h"
#include "core/viewmodels/MultiMachineViewModel.h"
#include "core/viewmodels/AmsMaterialsViewModel.h"
#include "core/viewmodels/AiViewModel.h"
// ThemeTokens and ThemeState live in src/core/theme so core and QML layers
// share a single palette definition without depending on renderer headers.
#include "core/theme/ThemeTokens.h"
#include "core/ai/AppToolRegistry.h"
#include "core/ai/McpHttpServer.h"

#include <QByteArray>
#include <QGuiApplication>
#include <QFont>
#include <iterator>
#include <type_traits>
#include <utility>
#include <QUrl>
#include <algorithm>
#include <QTimer>
#include <QRandomGenerator>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QDesktopServices>
#include <QHostInfo>
#include <QSettings>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QMetaEnum>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QStandardPaths>
#include <QSurfaceFormat>
#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGRendererInterface>
#include <QSysInfo>
#include <QDir>
#ifdef Q_OS_WINDOWS
// U04 (systemInfo totalRamMb): upstream SysInfoDialog samples the total
// physical RAM (SysInfoDialog.cpp:59 "Total RAM size [MB]" via
// total_physical_memory()) — the Qt6 build reads it through GlobalMemoryStatusEx.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif /* Q_OS_WINDOWS */

// 主题：S6 起 C++ 侧不再私有调色板——kThemes 三档纯深色表已删，主题真值是
// RhiViewport.h 的 ThemeTokens 明暗双档常量表，经 ThemeState 单例分发；
// Backend 只负责把活动档投影成 themeTokens QVariantMap 给 QML（Theme.qml）。
// uiScale 预设
static const double kScales[] = {1.0, 1.25, 1.5, 1.75, 2.0};
// 语言代码映射
static const char *kLangCodes[] = {"zh_CN", "en", "ja", "ko", "de", "fr"};


// ------- 外观实现 -------

// S6: the single theme dispatch (see BackendContext.h). The stored index is
// a raw int (draft/commit transaction semantics in SettingsViewModel keep
// out-of-range values round-trippable); consumption clamps onto the
// two-value axis: <=0 dark, anything else light.
void BackendContext::applyTheme(int idx)
{
  ThemeState::instance().setDark(idx <= 0);
  emit themeChanged();
}

QString BackendContext::qmlTheme() const
{
  return ThemeState::instance().isDark() ? QStringLiteral("dark")
                                         : QStringLiteral("light");
}

QVariantMap BackendContext::themeTokens() const
{
  const auto &palette = ThemeTokens::palette(ThemeState::instance().isDark());
  const auto &staticTokens = ThemeTokens::staticTokens();
  const auto color = [](const char *hex) { return QColor(QLatin1String(hex)); };
  QVariantList severity;
  severity.reserve(10);
  for (const char *hex : palette.severityColors)
    severity.append(color(hex));
  QVariantMap map;
  map.insert(QStringLiteral("bgBase"), color(palette.bgBase));
  map.insert(QStringLiteral("bgSurface"), color(palette.bgSurface));
  map.insert(QStringLiteral("bgPanel"), color(palette.bgPanel));
  map.insert(QStringLiteral("bgCard"), color(palette.bgCard));
  map.insert(QStringLiteral("surfaceDeep"), color(palette.surfaceDeep));
  map.insert(QStringLiteral("bannerSurface"), color(palette.bannerSurface));
  map.insert(QStringLiteral("overlayBorder"), color(palette.overlayBorder));
  map.insert(QStringLiteral("separator"), color(palette.separator));
  map.insert(QStringLiteral("bgElevated"), color(palette.bgElevated));
  map.insert(QStringLiteral("bgInset"), color(palette.bgInset));
  map.insert(QStringLiteral("bgFloating"), color(palette.bgFloating));
  map.insert(QStringLiteral("bgHover"), color(palette.bgHover));
  map.insert(QStringLiteral("bgPressed"), color(palette.bgPressed));
  map.insert(QStringLiteral("bgTooltip"), color(palette.bgTooltip));
  map.insert(QStringLiteral("accentSubtle"), color(palette.accentSubtle));
  map.insert(QStringLiteral("accentSubtlePressed"),
             color(palette.accentSubtlePressed));
  map.insert(QStringLiteral("textPrimary"), color(palette.textPrimary));
  map.insert(QStringLiteral("textSecondary"), color(palette.textSecondary));
  map.insert(QStringLiteral("textTertiary"), color(palette.textTertiary));
  map.insert(QStringLiteral("textDisabled"), color(palette.textDisabled));
  map.insert(QStringLiteral("textMuted"), color(palette.textMuted));
  map.insert(QStringLiteral("borderDefault"), color(palette.borderDefault));
  map.insert(QStringLiteral("borderSubtle"), color(palette.borderSubtle));
  map.insert(QStringLiteral("borderStrong"), color(palette.borderStrong));
  map.insert(QStringLiteral("borderInput"), color(palette.borderInput));
  map.insert(QStringLiteral("borderActive"), color(palette.borderActive));
  map.insert(QStringLiteral("chromeSurface"), color(palette.chromeSurface));
  map.insert(QStringLiteral("chromeSurfaceAlt"), color(palette.chromeSurfaceAlt));
  map.insert(QStringLiteral("chromeHover"), color(palette.chromeHover));
  map.insert(QStringLiteral("chromePressed"), color(palette.chromePressed));
  map.insert(QStringLiteral("chromeBorder"), color(palette.chromeBorder));
  map.insert(QStringLiteral("chromeText"), color(palette.chromeText));
  map.insert(QStringLiteral("chromeTextMuted"), color(palette.chromeTextMuted));
  map.insert(QStringLiteral("statusSuccess"), color(palette.statusSuccess));
  map.insert(QStringLiteral("statusWarning"), color(palette.statusWarning));
  map.insert(QStringLiteral("statusError"), color(palette.statusError));
  map.insert(QStringLiteral("statusInfo"), color(palette.statusInfo));
  map.insert(QStringLiteral("bgErrorSubtle"), color(palette.bgErrorSubtle));
  map.insert(QStringLiteral("bgWarningSubtle"), color(palette.bgWarningSubtle));
  map.insert(QStringLiteral("scrollBarColor"), color(palette.scrollBarColor));
  map.insert(QStringLiteral("scrollBarHoverColor"),
             color(palette.scrollBarHoverColor));
  map.insert(QStringLiteral("scrollBarTrackColor"),
             color(palette.scrollBarTrackColor));
  map.insert(QStringLiteral("switchTrackOff"), color(palette.switchTrackOff));
  map.insert(QStringLiteral("switchKnob"), color(palette.switchKnob));
  map.insert(QStringLiteral("menuBackground"), color(palette.menuBackground));
  map.insert(QStringLiteral("controlDisabledBg"),
             color(palette.controlDisabledBg));
  map.insert(QStringLiteral("controlDisabledText"),
             color(palette.controlDisabledText));
  map.insert(QStringLiteral("severityColors"), severity);
  map.insert(QStringLiteral("titleBandTop"), color(palette.titleBandTop));
  map.insert(QStringLiteral("titleBandBottom"), color(palette.titleBandBottom));
  map.insert(QStringLiteral("sidebarHairline"), color(palette.sidebarHairline));
  map.insert(QStringLiteral("tabStripLine"), color(palette.tabStripLine));
  map.insert(QStringLiteral("presetBorder"), color(palette.presetBorder));
  map.insert(QStringLiteral("presetBorderHover"),
             color(palette.presetBorderHover));
  map.insert(QStringLiteral("accent"), color(staticTokens.accent));
  map.insert(QStringLiteral("plateLabel"), color(staticTokens.plateLabel));
  map.insert(QStringLiteral("sidebarAccent"),
             color(staticTokens.sidebarAccent));
  map.insert(QStringLiteral("presetFocusBg"),
             color(staticTokens.presetFocusBg));
  map.insert(QStringLiteral("presetDirty"), color(staticTokens.presetDirty));
  return map;
}

void BackendContext::requestTheme(const QString &name)
{
  // Same validation Theme.setTheme always applied; unknown names are
  // ignored so a stale caller cannot corrupt the stored key.
  if (name != QLatin1String("dark") && name != QLatin1String("light"))
    return;
  const int idx = name == QLatin1String("light") ? 1 : 0;
  // Persist the merged single storage key, then run the one dispatch
  // through SettingsViewModel: setThemeIndex guards on a real draft change,
  // so a redundant toggle is a no-op and the signal fires exactly when the
  // theme actually flips. Persist-then-set keeps the store and the draft
  // coherent for a later Preferences Cancel (which reloads from the store).
  QSettings s;
  s.setValue(QStringLiteral("themeIndex"), idx);
  if (settingsViewModel_)
    settingsViewModel_->setThemeIndex(idx);
}

QString BackendContext::displayProjectTitle() const
{
  // 优先使用 EditorViewModel 的 projectName
  if (editorViewModel_) {
    const QString name = editorViewModel_->property("projectName").toString();
    if (!name.isEmpty())
      return name;
  }
  // 回退：从 projectViewModel 的 currentProjectPath 提取文件名
  if (projectViewModel_) {
    const QString path = projectViewModel_->property("currentProjectPath").toString();
    if (!path.isEmpty()) {
      const QFileInfo fi(path);
      return fi.fileName();
    }
  }
  return tr("未命名");
}

void BackendContext::applyLanguage(int idx)
{
  if (idx < 0 || idx >= static_cast<int>(std::size(kLangCodes)))
    return;

  if (m_translator)
  {
    QCoreApplication::removeTranslator(m_translator);
    delete m_translator;
    m_translator = nullptr;
  }

  m_translator = new QTranslator(this);
  const QString qmFile = QString(":/i18n/%1.qm").arg(kLangCodes[idx]);
  if (m_translator->load(qmFile))
    QCoreApplication::installTranslator(m_translator);
  else
  {
    delete m_translator;
    m_translator = nullptr;
  }
  if (configViewModel_)
    configViewModel_->setDisplayLanguage(QString::fromLatin1(kLangCodes[idx]));
  emit languageChanged();
  // WR-06: tr("未命名") 占位符在 displayProjectTitle 内惰性求值，需要显式 emit
  // displayProjectTitleChanged 让 QML 绑定重新求值并刷新本地化占位符。
  emit displayProjectTitleChanged();
}

void BackendContext::applyFontSize(int size)
{
  if (QGuiApplication *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
  {
    QFont f = app->font();
    f.setPixelSize(size);
    app->setFont(f);
  }
}

void BackendContext::applyUiScale(int idx)
{
  if (idx < 0 || idx >= static_cast<int>(std::size(kScales)))
    return;
  // Q11-①: QT_SCALE_FACTOR is only honored before QGuiApplication exists
  // (main_qml.cpp maps the pre-launch "ui/scaleFactor" key of the dedicated
  // "OWzx/UI" store onto the env var), so a scale change can never take
  // effect in the live process. Write that real key instead of the former
  // in-memory m_uiScale — which had zero consumers and never reached the
  // key, making the preference a silent no-op.
  auto uiStore = OWzx::uiSettings();
  uiStore.setValue(QStringLiteral("ui/scaleFactor"), kScales[idx]);
}

// ── Dead-control elimination: real behaviors for the former placeholder
// Help-menu items / dialog buttons (upstream MainFrame help menu,
// NetworkTestDialog, PrintHostDialog). ──────────────────────────────────────

namespace {
// Mirrors the OWZX_VERSION compat constant generated into
// build/libslic3r_generated/buildinfo.h (2.4.0-dev line). Kept local so the
// QML layer does not depend on the generated include path.
constexpr const char *kOwzxUpdateVersion = "2.4.0";
constexpr const char *kOwzxUpdateRepoApi =
    "https://api.github.com/repos/wzx011011/3DPrinter_Qt6/releases/latest";

QVector<int> splitVersionParts(const QString &version)
{
  QVector<int> parts;
  QString current;
  for (const QChar ch : version) {
    if (ch.isDigit()) {
      current += ch;
    } else if (!current.isEmpty()) {
      parts.append(current.toInt());
      current.clear();
      if (parts.size() == 3)
        break;
    }
  }
  if (!current.isEmpty() && parts.size() < 3)
    parts.append(current.toInt());
  while (parts.size() < 3)
    parts.append(0);
  return parts;
}

bool remoteVersionNewer(const QString &remoteTag)
{
  // Strip a leading 'v'/'V' and any -suffix; compare the first three numeric
  // components component-wise.
  QString remote = remoteTag.trimmed();
  if (remote.startsWith(QLatin1Char('v')) || remote.startsWith(QLatin1Char('V')))
    remote.remove(0, 1);
  const int dash = remote.indexOf(QLatin1Char('-'));
  if (dash >= 0)
    remote.truncate(dash);
  const QVector<int> r = splitVersionParts(remote);
  const QVector<int> l = splitVersionParts(QString::fromLatin1(kOwzxUpdateVersion));
  for (int i = 0; i < 3; ++i) {
    if (r[i] != l[i])
      return r[i] > l[i];
  }
  return false;
}
}  // namespace

QNetworkAccessManager *BackendContext::probeNam()
{
  if (!probeNam_)
    probeNam_ = new QNetworkAccessManager(this);
  return probeNam_;
}

void BackendContext::setUpdateCheckRunning(bool running)
{
  if (updateCheckRunning_ == running)
    return;
  updateCheckRunning_ = running;
  emit updateCheckRunningChanged();
}

void BackendContext::checkForUpdates()
{
  // Upstream Help > Check for Update (MainFrame.cpp:2160): async release
  // check with a user-visible result either way.
  if (updateCheckRunning_)
    return;
  setUpdateCheckRunning(true);
  QNetworkRequest request(QUrl(QString::fromLatin1(kOwzxUpdateRepoApi)));
  request.setRawHeader("User-Agent", "OWzxSlicer");
  request.setTransferTimeout(10000);
  QNetworkReply *reply = probeNam()->get(request);
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    reply->deleteLater();
    setUpdateCheckRunning(false);
    if (reply->error() != QNetworkReply::NoError) {
      const QString message = tr("更新检查失败：%1").arg(reply->errorString());
      qWarning("[Backend] update check failed: %s", reply->errorString().toUtf8().constData());
      postNotification(message, tr("检查更新"), NotiError);
      emit updateCheckFinished(false, false, message);
      return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    const QString tag = doc.object().value(QStringLiteral("tag_name")).toString();
    if (tag.isEmpty()) {
      const QString message = tr("更新服务器返回了无法解析的数据");
      postNotification(message, tr("检查更新"), NotiError);
      emit updateCheckFinished(false, false, message);
      return;
    }
    const bool available = remoteVersionNewer(tag);
    const QString message = available
        ? tr("发现新版本 %1，请到项目发布页下载。").arg(tag)
        : tr("当前已是最新版本（%1）。").arg(QString::fromLatin1(kOwzxUpdateVersion));
    postNotification(message, tr("检查更新"), NotiInfo);
    emit updateCheckFinished(true, available, message);
  });
}

bool BackendContext::openConfigFolder()
{
  // Upstream Help > Show Configuration Folder (MainFrame.cpp:2146,
  // desktop_open_datadir_folder).
  const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  if (!QDir(dir).exists())
    QDir().mkpath(dir);
  return QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void BackendContext::runNetworkTest()
{
  // Upstream NetworkTestDialog connectivity probe: DNS resolve followed by an
  // HTTPS GET whose round-trip time is reported as the latency.
  QElapsedTimer dnsTimer;
  dnsTimer.start();
  QHostInfo::lookupHost(QStringLiteral("api.github.com"), this,
                        [this](const QHostInfo &dns) {
    const bool dnsOk = dns.error() == QHostInfo::NoError && !dns.addresses().isEmpty();
    // U04: the resolved address feeds the dialog log's ip event (upstream
    // Http::on_ip_resolve, NetworkTestDialog.cpp:285-288).
    const QString resolvedIp = dnsOk ? dns.addresses().first().toString() : QString();
    if (!dnsOk) {
      emit networkTestFinished(false, false, -1, tr("DNS 解析失败：%1").arg(dns.errorString()));
      return;
    }
    QNetworkRequest request(QUrl(QStringLiteral("https://api.github.com")));
    request.setRawHeader("User-Agent", "OWzxSlicer");
    // U04: 10 s to match upstream http.timeout_max(10)
    // (NetworkTestDialog.cpp:270).
    request.setTransferTimeout(10000);
    QElapsedTimer latencyTimer;
    latencyTimer.start();
    QNetworkReply *reply = probeNam()->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, latencyTimer, resolvedIp] {
      reply->deleteLater();
      // U04: only HTTP 200 counts as online, matching upstream
      // `if (status == 200) result = 0;` (NetworkTestDialog.cpp:275-277).
      // The previous `status.isValid()` check treated HTTP 500 as online.
      const QVariant httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
      const bool online = httpStatus.isValid() && httpStatus.toInt() == 200;
      const int latencyMs = static_cast<int>(latencyTimer.elapsed());
      QString detail;
      if (online)
        detail = tr("HTTPS 连接正常（ip %1，HTTP 200）").arg(resolvedIp);
      else if (httpStatus.isValid())
        detail = tr("HTTPS 连接失败：HTTP %1").arg(httpStatus.toInt());
      else
        detail = tr("HTTPS 连接失败：%1").arg(reply->errorString());
      emit networkTestFinished(true, online, latencyMs, detail);
    });
  });
  Q_UNUSED(dnsTimer);
}

namespace
{

// 5.2 batch B: accept the engine host_type config value ("repetier") or the
// display label ("Repetier"), case-insensitively, and map it to the table
// row (PrintHostCapabilities).
bool resolvePrintHostType(const QString &hostType, OWzx::PrintHostType &out)
{
  const QString needle = hostType.trimmed();
  if (needle.isEmpty())
    return false;
  for (const OWzx::PrintHostCapabilities &caps : OWzx::allCapabilities()) {
    if (caps.configValue.compare(needle, Qt::CaseInsensitive) == 0
        || caps.displayLabel.compare(needle, Qt::CaseInsensitive) == 0) {
      out = caps.type;
      return true;
    }
  }
  return false;
}

OWzx::PrintHostConfig printHostConfigFrom(const QString &hostUrl,
                                          const QString &apiKey,
                                          const QString &user,
                                          const QString &password,
                                          const QString &caFile,
                                          const QString &port = QString())
{
  OWzx::PrintHostConfig config;
  config.url = hostUrl.trimmed();
  config.apiKey = apiKey;
  config.user = user;
  config.password = password;
  config.caFile = caFile;
  config.port = port;
  return config;
}

} // namespace

// 5.2 batch B: upstream PrintHost::test routed by host type. The three D1
// clients run the real per-host validation; an unimplemented host reports
// honestly (never a fake validation).
void BackendContext::testPrintHost(const QString &hostType, const QString &hostUrl,
                                   const QString &apiKey,
                                   const QString &user,
                                   const QString &password,
                                   const QString &caFile)
{
  OWzx::PrintHostType resolved;
  if (!resolvePrintHostType(hostType, resolved)) {
    emit printHostTestFinished(false, tr("Unknown print host type: %1").arg(hostType));
    return;
  }
  // Shared ownership: the probe is async, the client must outlive this
  // method (the lambda captures the shared_ptr).
  const std::shared_ptr<OWzx::PrintHostClient> client =
      OWzx::createPrintHostClient(
          resolved, printHostConfigFrom(hostUrl, apiKey, user, password, caFile));
  if (!client) {
    emit printHostTestFinished(
        false, tr("Upload to %1 is not implemented yet.")
                   .arg(OWzx::capabilities(resolved).displayLabel));
    return;
  }
  client->test(probeNam(), [this, client](const OWzx::PrintHostTestOutcome &outcome) {
    emit printHostTestFinished(outcome.ok, outcome.message);
  });
}

// 5.2 batch B: the roster refresh. The injected provider (test hook) wins;
// otherwise the REAL host client answers and the batch-B anti-revival lock
// keeps the old local-device mock out of this path.
void BackendContext::refreshPrintHostPrinters(const QString &hostType,
                                              const QString &hostUrl,
                                              const QString &apiKey,
                                              const QString &user,
                                              const QString &password,
                                              const QString &caFile)
{
  PrintHostPrinterList::PrintHostPrinterQuery query;
  query.hostType = hostType;
  query.hostUrl = hostUrl;
  query.apiKey = apiKey;
  query.user = user;
  query.password = password;
  query.caFile = caFile;
  QString error;
  QStringList printers;
  if (m_printHostPrinterListProvider) {
    printers = m_printHostPrinterListProvider(query, &error);
    if (!error.isEmpty()) {
      // Upstream update_printers surfaces the failure and keeps the
      // existing candidates; the refresh result carries the error text
      // with an empty list.
      emit printHostPrintersRefreshed(QStringList(), error);
      return;
    }
    emit printHostPrintersRefreshed(PrintHostPrinterList::normalizePrinterList(printers),
                                    QString());
    return;
  }

  // Real provider path: resolve the host type and ask the client for its
  // roster (Repetier printer/list, Obico api/v1/printers/); a host without
  // a roster or a client reports honestly.
  OWzx::PrintHostType resolved;
  if (!resolvePrintHostType(hostType, resolved)) {
    emit printHostPrintersRefreshed(QStringList(),
                                    tr("Unknown print host type: %1").arg(hostType));
    return;
  }
  const std::shared_ptr<OWzx::PrintHostClient> client =
      OWzx::createPrintHostClient(
          resolved, printHostConfigFrom(hostUrl, apiKey, user, password, caFile));
  if (!client) {
    emit printHostPrintersRefreshed(
        QStringList(), tr("A printer roster requires an implemented host client "
                          "(%1 is not implemented yet).")
                           .arg(OWzx::capabilities(resolved).displayLabel));
    return;
  }
  client->fetchPrinters(probeNam(),
                        [this, client](const QStringList &roster, const QString &rosterError) {
                          if (!rosterError.isEmpty()) {
                            emit printHostPrintersRefreshed(QStringList(), rosterError);
                            return;
                          }
                          emit printHostPrintersRefreshed(
                              PrintHostPrinterList::normalizePrinterList(roster), QString());
                        });
}

void BackendContext::setPrintHostPrinterListProvider(
    PrintHostPrinterList::Provider provider)
{
  // WP10 (plan 5.2 section 3.3.6): tests and the future Repetier / Obico
  // host integration replace the default roster source through this point;
  // an empty provider restores the default local-device roster mock.
  m_printHostPrinterListProvider = std::move(provider);
}

// 5.2 Print Host batch A: read-only core capability projections. The
// PrintHostDialog used to carry a hardcoded 16-row literal table (with the
// UltiMaker row missing and the index space shifted against the engine
// enum); the QML now reads these instead.

QVariantList BackendContext::printHostCapabilityTable() const
{
  QVariantList rows;
  const auto &table = OWzx::allCapabilities();
  rows.reserve(table.size());
  for (const OWzx::PrintHostCapabilities &caps : table) {
    QVariantMap row;
    row.insert(QStringLiteral("configValue"), caps.configValue);
    row.insert(QStringLiteral("label"), caps.displayLabel);
    row.insert(QStringLiteral("browse"), caps.browse);
    row.insert(QStringLiteral("cloud"), caps.cloud);
    row.insert(QStringLiteral("login"), caps.login);
    row.insert(QStringLiteral("multiPrinter"), caps.multiPrinter);
    row.insert(QStringLiteral("canTest"), caps.canTest);
    row.insert(QStringLiteral("defaultUrl"), caps.defaultUrl);
    row.insert(QStringLiteral("webuiHidden"), caps.webuiHidden);
    row.insert(QStringLiteral("caDisabled"), caps.caDisabled);
    row.insert(QStringLiteral("apiKeyHidden"), caps.apiKeyHidden);
    row.insert(QStringLiteral("userPasswordSupported"), caps.userPasswordSupported);
    row.insert(QStringLiteral("implemented"), caps.implemented);
    rows.append(row);
  }
  return rows;
}

// ── 5.2 batch B: the upload queue projection ───────────────────────────────

OWzx::PrintHostUploadQueue *BackendContext::printHostQueue()
{
  if (!m_printHostUploadQueue) {
    m_printHostUploadQueue = std::make_unique<OWzx::PrintHostUploadQueue>(this);
    // Forward the queue surface onto the BackendContext signals the QML
    // dialogs consume (pure signal plumbing).
    connect(m_printHostUploadQueue.get(), &OWzx::PrintHostUploadQueue::jobEnqueued,
            this, [this](int id, const QString &filename, const QString &host,
                         qint64 sizeBytes) {
              emit printHostJobEnqueued(id, filename, host, sizeBytes);
            });
    connect(m_printHostUploadQueue.get(), &OWzx::PrintHostUploadQueue::jobProgress,
            this, [this](int id, int percent) { emit printHostJobProgress(id, percent); });
    connect(m_printHostUploadQueue.get(), &OWzx::PrintHostUploadQueue::jobCancelled,
            this, [this](int id) { emit printHostJobCancelled(id); });
    connect(m_printHostUploadQueue.get(), &OWzx::PrintHostUploadQueue::jobFailed,
            this, [this](int id, const QString &message) {
              emit printHostJobFailed(id, message);
            });
    connect(m_printHostUploadQueue.get(), &OWzx::PrintHostUploadQueue::jobFinished,
            this, [this](int id, bool switchToDeviceTab) {
              emit printHostJobFinished(id, switchToDeviceTab);
              // Upstream perform_job's switch_to_device_tab: the finished
              // upload jumps to the Device/Monitor tab.
              if (switchToDeviceTab)
                requestSelectTab(tpDevice());
            });
    connect(m_printHostUploadQueue.get(), &OWzx::PrintHostUploadQueue::jobsChanged,
            this, &BackendContext::printHostJobsChanged);
  }
  return m_printHostUploadQueue.get();
}

QVariantList BackendContext::printHostJobs() const
{
  return const_cast<BackendContext *>(this)->printHostQueue()->jobs();
}

int BackendContext::printHostEnqueue(const QVariantMap &jobSpec)
{
  OWzx::PrintHostJob job;
  const QString hostType = jobSpec.value(QStringLiteral("hostType")).toString();
  if (!resolvePrintHostType(hostType, job.hostType)) {
    emit printHostJobFailed(-1, tr("Unknown print host type: %1").arg(hostType));
    return -1;
  }
  job.config = printHostConfigFrom(
      jobSpec.value(QStringLiteral("hostUrl")).toString(),
      jobSpec.value(QStringLiteral("apiKey")).toString(),
      jobSpec.value(QStringLiteral("user")).toString(),
      jobSpec.value(QStringLiteral("password")).toString(),
      jobSpec.value(QStringLiteral("caFile")).toString(),
      jobSpec.value(QStringLiteral("port")).toString());
  job.upload.sourcePath = jobSpec.value(QStringLiteral("sourcePath")).toString();
  job.upload.uploadPath = jobSpec.value(QStringLiteral("uploadPath")).toString();
  job.upload.group = jobSpec.value(QStringLiteral("group")).toString();
  job.upload.postAction = unsigned(jobSpec.value(QStringLiteral("postAction")).toInt());
  job.upload.plateIndex = jobSpec.value(QStringLiteral("plateIndex")).toInt();
  job.upload.use3mf = jobSpec.value(QStringLiteral("use3mf")).toBool();
  job.upload.removeSource = jobSpec.value(QStringLiteral("removeSource")).toBool();
  job.upload.switchToDeviceTab = jobSpec.value(QStringLiteral("switchToDeviceTab")).toBool();
  if (job.upload.sourcePath.isEmpty()) {
    // 5.2 batch B fix (coordinator review): the SendToHostDialog sends only
    // the REMOTE upload path -- the local sliced file resolves here in C++
    // (mirroring upstream Plater::send_gcode_legacy: export the active
    // plate to a temp file cleaned up with the job, or reuse the last
    // slice output). Explicit sourcePath callers keep their behavior.
    if (editorViewModel_ && editorViewModel_->canExportGCode()) {
      const QString tempPath = QDir::tempPath()
          + QStringLiteral("/owzx-sendhost-%1.gcode")
                .arg(QUuid::createUuid().toString(QUuid::Id128));
      if (editorViewModel_->exportPlateGCodeToPath(
              editorViewModel_->currentPlateIndex(), tempPath)
          && QFileInfo::exists(tempPath)) {
        job.upload.sourcePath = tempPath;
        job.upload.removeSource = true;
      }
    }
    if (job.upload.sourcePath.isEmpty()) {
      const QString lastGcode =
          editorViewModel_ ? editorViewModel_->lastGcodePath() : QString();
      if (!lastGcode.isEmpty() && QFileInfo::exists(lastGcode)) {
        job.upload.sourcePath = lastGcode;
        job.upload.removeSource = false;
      }
    }
    if (job.upload.sourcePath.isEmpty()) {
      emit printHostJobFailed(
          -1, tr("No sliced G-code is available to upload. Please slice the "
                 "plate first."));
      return -1;
    }
  } else if (!QFileInfo::exists(job.upload.sourcePath)) {
    emit printHostJobFailed(-1, tr("Upload source file is missing: %1")
                                    .arg(job.upload.sourcePath));
    return -1;
  }
  if (sliceService_) {
    job.sourceOutput = sliceService_->retainOutput(job.upload.sourcePath);
    if (job.sourceOutput)
      job.upload.removeSource = false; // The slice output owns its private file.
  }
  return printHostQueue()->enqueue(job);
}

void BackendContext::cancelPrintHostJob(int jobId)
{
  printHostQueue()->cancel(jobId);
}

bool BackendContext::hasActivePrintHostJobs() const
{
  return m_printHostUploadQueue && m_printHostUploadQueue->hasActiveJobs();
}

void BackendContext::fetchPrintHostGroups(const QString &hostType,
                                          const QString &hostUrl,
                                          const QString &apiKey,
                                          const QString &port,
                                          const QString &caFile)
{
  OWzx::PrintHostType resolved;
  if (!resolvePrintHostType(hostType, resolved)) {
    emit printHostGroupsFetched(QStringList(),
                                tr("Unknown print host type: %1").arg(hostType));
    return;
  }
  const std::shared_ptr<OWzx::PrintHostClient> client =
      OWzx::createPrintHostClient(
          resolved, printHostConfigFrom(hostUrl, apiKey, QString(), QString(), caFile, port));
  if (!client) {
    emit printHostGroupsFetched(
        QStringList(), tr("Model groups require an implemented host client."));
    return;
  }
  client->fetchGroups(probeNam(), [this, client](const QStringList &groups,
                                                 const QString &error) {
    emit printHostGroupsFetched(groups, error);
  });
}

QString BackendContext::recentUploadPathPrefix() const
{
  return appSettings_ ? appSettings_->recentUploadPathPrefix() : QString();
}

void BackendContext::setRecentUploadPathPrefix(const QString &prefix)
{
  if (appSettings_)
    appSettings_->setRecentUploadPathPrefix(prefix);
}

bool BackendContext::openDeviceTabPostUpload() const
{
  return appSettings_ ? appSettings_->openDeviceTabPostUpload() : true;
}

void BackendContext::setOpenDeviceTabPostUpload(bool enabled)
{
  if (appSettings_)
    appSettings_->setOpenDeviceTabPostUpload(enabled);
}

QVariantMap BackendContext::printHostCapabilities(const QString &configValue) const
{
  const OWzx::PrintHostCapabilities &caps =
      OWzx::capabilities(OWzx::hostTypeFromConfigValue(configValue));
  QVariantMap row;
  row.insert(QStringLiteral("configValue"), caps.configValue);
  row.insert(QStringLiteral("label"), caps.displayLabel);
  row.insert(QStringLiteral("browse"), caps.browse);
  row.insert(QStringLiteral("cloud"), caps.cloud);
  row.insert(QStringLiteral("login"), caps.login);
  row.insert(QStringLiteral("multiPrinter"), caps.multiPrinter);
  row.insert(QStringLiteral("canTest"), caps.canTest);
  row.insert(QStringLiteral("postActions"), unsigned(caps.postActions));
  row.insert(QStringLiteral("auth"), int(caps.auth));
  row.insert(QStringLiteral("defaultUrl"), caps.defaultUrl);
  row.insert(QStringLiteral("webuiHidden"), caps.webuiHidden);
  row.insert(QStringLiteral("caDisabled"), caps.caDisabled);
  row.insert(QStringLiteral("apiKeyHidden"), caps.apiKeyHidden);
  row.insert(QStringLiteral("userPasswordSupported"), caps.userPasswordSupported);
  row.insert(QStringLiteral("implemented"), caps.implemented);
  return row;
}

namespace OWzx
{

ThemeViewModel::ThemeViewModel(BackendContext *backend, QObject *parent)
    : QObject(parent)
    , m_backend(backend)
{
  if (m_backend) {
    connect(m_backend, &BackendContext::themeChanged, this, &ThemeViewModel::themeChanged);
    connect(m_backend, &BackendContext::languageChanged, this, &ThemeViewModel::languageChanged);
    connect(m_backend, &BackendContext::displayProjectTitleChanged, this, &ThemeViewModel::displayProjectTitleChanged);
  }
}

QString ThemeViewModel::qmlTheme() const { return m_backend ? m_backend->qmlTheme() : QStringLiteral("dark"); }
QVariantMap ThemeViewModel::themeTokens() const { return m_backend ? m_backend->themeTokens() : QVariantMap{}; }
QString ThemeViewModel::displayProjectTitle() const { return m_backend ? m_backend->displayProjectTitle() : QString{}; }
void ThemeViewModel::requestTheme(const QString &name) { if (m_backend) m_backend->requestTheme(name); }

} // namespace OWzx
