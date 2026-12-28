#include "NotificationViewModel.h"
#include "BackendContext.h"
#include "core/services/SliceService.h"

#include <QFileInfo>

#include "core/rendering/SceneRenderStore.h"
#include "core/services/DeviceServiceMock.h"
#include "core/services/MoonrakerDeviceService.h"
#include "core/services/NetworkService.h"
#include "core/services/CameraService.h"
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


int BackendContext::lastLatencyMs() const
{
  return m_lastLatencyMs;
}

void BackendContext::pushLatencySample(const QString &operation, int elapsedMs, const QString &detail)
{
  if (operation.isEmpty() || elapsedMs < 0)
    return;

  auto &stats = m_latencyStats[operation];
  stats.count += 1;
  stats.totalMs += elapsedMs;
  stats.lastMs = elapsedMs;
  stats.maxMs = std::max(stats.maxMs, elapsedMs);
  stats.samples.push_back(elapsedMs);
  constexpr int kMaxSamples = 120;
  if (stats.samples.size() > kMaxSamples)
    stats.samples.remove(0, stats.samples.size() - kMaxSamples);

  m_lastLatencyOperation = detail.isEmpty() ? operation : QStringLiteral("%1 (%2)").arg(operation, detail);
  m_lastLatencyMs = elapsedMs;

  if (elapsedMs > 120)
    qWarning() << "[Latency] slow" << operation << elapsedMs << "ms" << detail;
  else
    qInfo() << "[Latency]" << operation << elapsedMs << "ms" << detail;

  emit latencyChanged();
}

int BackendContext::percentile95(const QVector<int> &samples)
{
  if (samples.isEmpty())
    return 0;
  QVector<int> sorted = samples;
  std::sort(sorted.begin(), sorted.end());
  const int sampleCount = int(sorted.size());
  const int idx = std::min(sampleCount - 1, int((sampleCount - 1) * 0.95));
  return sorted[idx];
}

bool BackendContext::printSendCanCancel() const
{
  return deviceService_ && deviceService_->canCancelSendPrint();
}

void BackendContext::cancelPrintSend()
{
  // U11: PrintDialog 发送页的取消按钮。真实上传必须真的中止——否则对话框
  // 已回 prepare 页而任务仍会落到打印机，且重发会被在途守卫吞掉。
  if (deviceService_)
    deviceService_->cancelSendPrint();
}

void BackendContext::postError(const QString &message, int severity)
{
  if (!m_notificationsEnabled)
    return;

  // Phase 240 (NOTI-01): errors join the stacked surface instead of
  // replacing the current toast (upstream pushes a new PopNotification and
  // keeps the old ones visible, NotificationManager.cpp:2479-2505).
  NotificationEntry entry;
  entry.message = message;
  entry.severity = severity;
  entry.timestamp = QDateTime::currentDateTime();
  pushNotificationEntry(entry, /*dedupByTypeOnly=*/false);
}

void BackendContext::postNotification(const QString &message, const QString &title, int severity)
{
  if (!m_notificationsEnabled)
    return;

  NotificationEntry entry;
  entry.message = message;
  entry.title = title;
  entry.severity = severity;
  entry.timestamp = QDateTime::currentDateTime();
  pushNotificationEntry(entry, /*dedupByTypeOnly=*/false);
}

int BackendContext::notificationImportanceRank(const NotificationEntry &e)
{
  // Upstream NotificationLevel (NotificationManager.hpp:158-180) is sorted by
  // importance: ProgressBar(1) < Hint(2) < Regular(3) < PrintInfo(4) <
  // PrintInfoShort(5) < Important(6) < Warning(7) < SeriousWarning(8) <
  // Error(9). Map the Qt NotiLevel enum onto that ladder.
  switch (e.severity)
  {
  case NotiProgress:
  case NotiSlicingProgress:
    return 1; // ProgressBarNotificationLevel
  case NotiHint:
    return 2; // HintNotificationLevel
  case NotiPrintInfo:
    return 4; // PrintInfoNotificationLevel
  case NotiPrintInfoShort:
    return 5; // PrintInfoShortNotificationLevel
  case NotiWarning:
    return 7; // WarningNotificationLevel
  case NotiSeriousWarning:
    return 8; // SeriousWarningNotificationLevel
  case NotiError:
    return 9; // ErrorNotificationLevel
  case NotiSuccess:
  case NotiInfo:
  default:
    // Persistent info (export/arrange ongoing) behaves like upstream
    // ImportantNotificationLevel (no fade-out); everything else is Regular.
    return e.persistent ? 6 : 3;
  }
}

void BackendContext::archiveNotification(const NotificationEntry &entry)
{
  m_notificationHistory.prepend(entry);
  // NOTI-02: upstream sorts the live notification vector by importance before
  // rendering (sort_notifications, NotificationManager.cpp:3136 + 3232-3242;
  // stable, so equal levels keep insertion order; the level ladder in
  // NotificationManager.hpp:199-221 puts ErrorNotificationLevel at the
  // "Top most position"). The Qt6 history list renders top-down, so the same
  // stable sort with the same comparator as the live stack
  // (notificationImportanceRank, most important first) puts the most severe
  // entry on top while equal-importance entries stay newest first (prepend
  // order).
  std::stable_sort(m_notificationHistory.begin(), m_notificationHistory.end(),
                   [](const NotificationEntry &a, const NotificationEntry &b)
                   { return notificationImportanceRank(a) > notificationImportanceRank(b); });
  ++m_unreadHistoryCount;
  if (m_notificationHistory.size() > 100)
    m_notificationHistory.removeLast();
  emit historyChanged();
}

void BackendContext::retireNotificationType(int type)
{
  // Remove queued progress before freeing a visible slot. A completed or
  // cancelled job must never be promoted back into the active stack.
  const auto retire = [this, type](auto &entries) {
    bool removed = false;
    for (auto i = entries.size(); i > 0; --i)
    {
      if (entries.at(i - 1).type != type)
        continue;
      archiveNotification(entries.takeAt(i - 1));
      removed = true;
    }
    return removed;
  };
  const bool queued = retire(m_notificationQueue);
  if (retire(m_activeNotifications))
    showNextNotification();
  else if (queued)
    emit errorChanged(); // pendingNotificationCount changed
}

void BackendContext::pushNotificationEntry(NotificationEntry entry, bool dedupByTypeOnly)
{
  // Like NotificationManager::activate_existing, match against every live
  // notification. A queued entry retains both its ID and its FIFO position.
  const auto update = [&entry, dedupByTypeOnly](auto &entries) {
    for (auto &live : entries)
    {
      if (live.type != entry.type || (!dedupByTypeOnly &&
          (live.message != entry.message || live.title != entry.title)))
        continue;
      entry.id = live.id;
      // A new state of the same live operation is not another occurrence.
      // Only duplicate messages earn the repeat badge.
      if (!dedupByTypeOnly)
      {
        entry.repeatCount = live.repeatCount;
        entry.repeatCount += 1;
      }
      live = std::move(entry);
      return true;
    }
    return false;
  };

  if (!update(m_activeNotifications))
  {
    if (update(m_notificationQueue))
      return; // No visible fields or counts changed.
    entry.id = m_nextNotificationId++;
    if (m_activeNotifications.size() < kMaxVisibleNotifications)
      m_activeNotifications.append(std::move(entry));
    else
      m_notificationQueue.enqueue(std::move(entry));
  }

  // Importance ordering (upstream sort_notifications, NotificationManager.
  // cpp:2633-2639): stable sort so equal-importance entries keep insertion
  // order. The list is MOST important first so the QML column renders errors
  // at the top (upstream renders bottom-up with Error at the "Top most
  // position").
  std::stable_sort(m_activeNotifications.begin(), m_activeNotifications.end(),
                   [](const NotificationEntry &a, const NotificationEntry &b)
                   { return notificationImportanceRank(a) > notificationImportanceRank(b); });

  syncCurrentNotificationFromStack();
  emit errorChanged();
}

void BackendContext::syncCurrentNotificationFromStack()
{
  // Legacy single-toast view: the NEWEST entry (last in insertion order)
  // keeps driving lastError*/currentNotification* so all pre-Phase-240
  // callers and tests see "last post wins" semantics.
  if (!m_activeNotifications.isEmpty())
  {
    // Find the newest by id (ids are monotonic; the sort reordered the list).
    int newestIdx = 0;
    for (int i = 1; i < m_activeNotifications.size(); ++i)
      if (m_activeNotifications[i].id > m_activeNotifications[newestIdx].id)
        newestIdx = i;
    m_currentNotification = m_activeNotifications[newestIdx];
    lastErrorMessage_ = m_currentNotification.message;
    lastErrorSeverity_ = m_currentNotification.severity;
    lastErrorTitle_ = m_currentNotification.title;
  }
  else
  {
    m_currentNotification = {};
    lastErrorMessage_.clear();
    lastErrorTitle_.clear();
    lastErrorSeverity_ = -1;
  }
}

void BackendContext::dismissNotification()
{
  // Dismiss the NEWEST entry (legacy single-toast behavior: the visible
  // toast being closed was the current one).
  if (!m_activeNotifications.isEmpty())
  {
    int newestIdx = 0;
    for (int i = 1; i < m_activeNotifications.size(); ++i)
      if (m_activeNotifications[i].id > m_activeNotifications[newestIdx].id)
        newestIdx = i;
    const NotificationEntry dismissed = m_activeNotifications.takeAt(newestIdx);
    archiveNotification(dismissed);
  }
  showNextNotification();
}

void BackendContext::dismissNotificationById(int id)
{
  for (int i = 0; i < m_activeNotifications.size(); ++i)
  {
    if (m_activeNotifications[i].id != id)
      continue;
    const NotificationEntry dismissed = m_activeNotifications.takeAt(i);
    archiveNotification(dismissed);
    showNextNotification();
    return;
  }
}

void BackendContext::confirmNotificationById(int id)
{
  for (const NotificationEntry &entry : std::as_const(m_activeNotifications))
  {
    if (entry.id == id && entry.requiresConfirm)
    {
      dismissNotificationById(id);
      return;
    }
  }
}

void BackendContext::cancelNotificationById(int id)
{
  for (const NotificationEntry &entry : std::as_const(m_activeNotifications))
  {
    if (entry.id == id && entry.requiresConfirm)
    {
      dismissNotificationById(id);
      return;
    }
  }
}

void BackendContext::cancelNotificationAction(int id)
{
  // U3: upstream on_cancel_button semantics (SlicingProgressNotification
  // .cpp:161-170): run the cancel callback; when it reports nothing to
  // cancel any more (service already idle), drop the notification outright
  // (callback-false -> set_progress_state(SP_NO_SLICING)). The service
  // workers own the terminal report -- cancelSlice/cancelExport/cancelLoad
  // only flip their shared atomic flags, and the completion lambdas deliver
  // sliceFailed / exportFailed / loadFinished on the GUI thread, which
  // retire the entry via the connections in the constructor.
  for (int i = 0; i < m_activeNotifications.size(); ++i)
  {
    NotificationEntry &entry = m_activeNotifications[i];
    if (entry.id != id || !entry.cancellable)
      continue;

    QString cancellingText;
    switch (entry.type)
    {
    case NotiTypeSlicingProgress:
      if (!sliceService_ || !sliceService_->slicing())
      {
        dismissNotificationById(id);
        return;
      }
      sliceService_->cancelSlice();
      cancellingText = tr("正在取消切片...");
      break;
    case NotiTypeExportOngoing:
      if (!sliceService_ || !sliceService_->exportBusy())
      {
        dismissNotificationById(id);
        return;
      }
      sliceService_->cancelExport();
      cancellingText = tr("正在取消导出...");
      break;
    case NotiTypeProgressBar:
      if (!projectService_ || !projectService_->loading())
      {
        dismissNotificationById(id);
        return;
      }
      projectService_->cancelLoad();
      cancellingText = tr("正在取消导入...");
      break;
    default:
      return; // no cancel target behind this type; QML only renders the
              // button for cancellable entries
    }
    entry.message = cancellingText;
    syncCurrentNotificationFromStack();
    emit errorChanged();
    return;
  }
}

void BackendContext::activateNotificationHypertext(int id)
{
  // Upstream render_hypertext (NotificationManager.cpp:734-753): the click
  // handler runs the notification callback and, when it returns true, calls
  // close(). The mock backend carries no jump-to-object/option targets, so
  // activation only acknowledges + closes the clicked entry (upstream
  // ValidateError links also close, NotificationManager.cpp:1997).
  for (const NotificationEntry &entry : std::as_const(m_activeNotifications))
  {
    if (entry.id == id && !entry.hypertext.isEmpty())
    {
      dismissNotificationById(id);
      return;
    }
  }
}

void BackendContext::clearError()
{
  dismissNotification();
}

void BackendContext::showNextNotification()
{
  // Pull one queued entry into the freed visible slot (upstream pops from
  // m_pop_notifications only on finish; the overflow queue is the Qt6
  // screen-space bound).
  if (m_activeNotifications.size() < kMaxVisibleNotifications && !m_notificationQueue.isEmpty())
  {
    const auto entry = m_notificationQueue.dequeue();
    m_activeNotifications.append(entry);
    std::stable_sort(m_activeNotifications.begin(), m_activeNotifications.end(),
                     [](const NotificationEntry &a, const NotificationEntry &b)
                     { return notificationImportanceRank(a) > notificationImportanceRank(b); });
  }
  syncCurrentNotificationFromStack();
  emit errorChanged();
}

QVariantList BackendContext::notificationStack() const
{
  QVariantList list;
  list.reserve(m_activeNotifications.size());
  for (const NotificationEntry &e : m_activeNotifications)
  {
    QVariantMap m;
    m.insert(QStringLiteral("id"), e.id);
    m.insert(QStringLiteral("message"), e.message);
    m.insert(QStringLiteral("title"), e.title);
    m.insert(QStringLiteral("severity"), e.severity);
    m.insert(QStringLiteral("type"), e.type);
    m.insert(QStringLiteral("persistent"), e.persistent);
    m.insert(QStringLiteral("hasProgress"), e.hasProgress);
    m.insert(QStringLiteral("cancellable"), e.cancellable);
    m.insert(QStringLiteral("progressValue"), e.progressValue);
    m.insert(QStringLiteral("repeatCount"), e.repeatCount);
    m.insert(QStringLiteral("requiresConfirm"), e.requiresConfirm);
    m.insert(QStringLiteral("showExportButton"), e.showExportButton);
    m.insert(QStringLiteral("showPreviewButton"), e.showPreviewButton);
    m.insert(QStringLiteral("hypertext"), e.hypertext);
    list.append(m);
  }
  return list;
}

int BackendContext::pendingNotificationCount() const
{
  return m_notificationQueue.size();
}

int BackendContext::currentNotificationProgress() const
{
  return m_currentNotification.progressValue;
}

bool BackendContext::currentNotificationHasProgress() const
{
  return m_currentNotification.hasProgress;
}

bool BackendContext::currentNotificationPersistent() const
{
  return m_currentNotification.persistent;
}

void BackendContext::updateNotificationProgress(int value)
{
  // Update the progress on the newest entry AND its stacked twin so the
  // visible toast and the legacy getter stay in lockstep.
  m_currentNotification.progressValue = qBound(
    m_currentNotification.progressMin,
    value,
    m_currentNotification.progressMax);
  for (NotificationEntry &e : m_activeNotifications)
  {
    if (e.id == m_currentNotification.id)
    {
      e.progressValue = m_currentNotification.progressValue;
      break;
    }
  }
  emit errorChanged();
}

void BackendContext::confirmCurrentNotification()
{
  // 对齐上游 notification_manager::confirm
  m_currentNotification.persistent = false;
  m_currentNotification.requiresConfirm = false;
  for (NotificationEntry &e : m_activeNotifications)
  {
    if (e.id == m_currentNotification.id)
    {
      e.persistent = false;
      e.requiresConfirm = false;
      break;
    }
  }
  dismissNotification();
}

void BackendContext::cancelCurrentNotification()
{
  m_currentNotification.persistent = false;
  m_currentNotification.requiresConfirm = false;
  for (NotificationEntry &e : m_activeNotifications)
  {
    if (e.id == m_currentNotification.id)
    {
      e.persistent = false;
      e.requiresConfirm = false;
      break;
    }
  }
  dismissNotification();
}

// ------- 专用通知类型实现（对齐上游 NotificationManager 专用通知） -------

int BackendContext::currentNotificationType() const
{
  return m_currentNotification.type;
}

bool BackendContext::currentNotificationShowExport() const
{
  return m_currentNotification.showExportButton;
}

bool BackendContext::currentNotificationShowPreview() const
{
  return m_currentNotification.showPreviewButton;
}

void BackendContext::postSlicingProgress(int percent, const QString &stage)
{
  if (!m_notificationsEnabled || !m_showProgressNotifications)
    return;

  NotificationEntry entry;
  entry.type = NotiTypeSlicingProgress;
  entry.severity = NotiSlicingProgress;
  entry.persistent = true;
  entry.hasProgress = true;
  // U3: the cancel button (upstream SP_PROGRESS state: "never fades outs,
  // no close button, has cancel button", SlicingProgressNotification.hpp:18).
  entry.cancellable = true;
  entry.progressValue = qBound(0, percent, 100);
  entry.title = tr("切片中");
  entry.message = stage.isEmpty()
      ? tr("正在切片... %1%").arg(percent)
      : tr("%1... %2%").arg(stage, QString::number(percent));
  entry.timestamp = QDateTime::currentDateTime();

  // Phase 240 (NOTI-01): progress notifications update the LIVE slicing
  // entry in place (upstream SlicingProgressNotification updates the same
  // PopNotification, NotificationManager.cpp:2248) via the type-only dedup
  // in pushNotificationEntry.
  pushNotificationEntry(entry, /*dedupByTypeOnly=*/true);
}

void BackendContext::postSlicingComplete()
{
  if (!m_notificationsEnabled)
  {
    // Notifications may have been disabled while the slice was running.
    retireNotificationType(NotiTypeSlicingProgress);
    return;
  }

  NotificationEntry entry;
  entry.type = NotiTypeSlicingProgress;
  entry.severity = NotiSuccess;
  entry.title = tr("切片完成");
  entry.message = tr("切片已完成，可以预览或导出 G-code");
  entry.persistent = true;
  entry.requiresConfirm = false;
  entry.showExportButton = true;
  entry.showPreviewButton = true;
  entry.timestamp = QDateTime::currentDateTime();

  // Replaces the slicing progress entry (same type-only dedup).
  pushNotificationEntry(entry, /*dedupByTypeOnly=*/true);
}

void BackendContext::postExportFinished(const QString &filePath)
{
  postNotification(tr("已导出到: %1").arg(QFileInfo(filePath).fileName()),
                   tr("导出完成"), NotiSuccess);
}

void BackendContext::postExportOngoing(const QString &stage)
{
  NotificationEntry entry;
  entry.type = NotiTypeExportOngoing;
  entry.severity = NotiInfo;
  entry.title = tr("导出中");
  entry.message = stage.isEmpty() ? tr("正在导出 G-code...") : stage;
  entry.persistent = true;
  // U3: export joins the cancel family (upstream cancel_callback stops the
  // background process regardless of slice/export phase; the Qt side
  // carries the export cancel on SliceService::cancelExport's own flag).
  entry.cancellable = true;
  entry.timestamp = QDateTime::currentDateTime();

  // Phase 240 (NOTI-01): type-only dedup updates the live export-ongoing
  // entry in place (upstream ExportOngoing updates the same notification).
  pushNotificationEntry(entry, /*dedupByTypeOnly=*/true);
}

void BackendContext::postImportProgress(int percent, const QString &stage)
{
  // U3: 3MF/模型导入进度（上游 ProgressBarNotification，NotificationManager
  // .hpp:107 "Progress bar with cancel button, cannot be closed"）。只在通
  // 知开启时投递；小文件从首个 tick 到 loadFinished 只闪现一瞬，大文件则
  // 获得全程进度 + 取消。
  if (!m_notificationsEnabled || !m_showProgressNotifications)
    return;

  NotificationEntry entry;
  entry.type = NotiTypeProgressBar;
  entry.severity = NotiProgress;
  entry.persistent = true;
  entry.hasProgress = true;
  entry.cancellable = true;
  entry.progressValue = qBound(0, percent, 100);
  entry.title = tr("导入中");
  entry.message = stage.isEmpty()
      ? tr("正在导入... %1%").arg(percent)
      : tr("%1... %2%").arg(stage, QString::number(percent));
  entry.timestamp = QDateTime::currentDateTime();

  // 类型内去重：进度 tick 原地更新同一条目（同 postSlicingProgress）。
  pushNotificationEntry(entry, /*dedupByTypeOnly=*/true);
}

void BackendContext::postPlaterWarning(const QString &message)
{
  // PlaterWarning: 对象超出打印范围但不禁止切片（对齐上游 NormalNotificationLevel）
  postNotification(message, tr("工作区警告"), NotiWarning);
}

void BackendContext::postPlaterError(const QString &message)
{
  // PlaterError: 对象超出打印范围，无法切片（对齐上游 ErrorNotificationLevel）
  postNotification(message, tr("工作区错误"), NotiError);
}

void BackendContext::postValidateError(const QString &message)
{
  // ValidateError: 切片验证错误（对齐上游 NormalNotificationLevel）
  postNotification(message, tr("验证错误"), NotiError);
}

void BackendContext::postValidateWarning(const QString &message, const QString &source)
{
  if (!m_notificationsEnabled)
    return;
  NotificationEntry entry;
  entry.validationSource = source.isEmpty() ? message : source;
  entry.message = message;
  entry.title = tr("验证警告");
  entry.severity = NotiWarning;
  entry.timestamp = QDateTime::currentDateTime();
  pushNotificationEntry(entry, false);
}

void BackendContext::postArrangeOngoing(int percent)
{
  if (!m_notificationsEnabled)
    return;
  NotificationEntry entry;
  entry.type = NotiTypeArrangeOngoing;
  entry.severity = NotiInfo;
  entry.title = tr("排列中");
  entry.message = tr("正在自动排列... %1%").arg(qBound(0, percent, 100));
  entry.persistent = true;
  entry.timestamp = QDateTime::currentDateTime();

  // Phase 240 (NOTI-01): type-only dedup updates the live arrange entry.
  pushNotificationEntry(entry, /*dedupByTypeOnly=*/true);
}

// ------- 提示数据库实现（对齐上游 HintDatabase） -------

void BackendContext::initHintDatabase()
{
  // 对齐上游 HintDatabase::load_hints_from_file
  // 从 Qt 资源中的 hints.json 加载提示数据（替代上游 hints.ini + boost::property_tree）
  QFile file(QStringLiteral(":/qml/data/hints.json"));
  if (!file.open(QIODevice::ReadOnly))
  {
    qWarning("[Backend] hints.json not found, using fallback hints");
    initFallbackHintDatabase();
    return;
  }

  const QByteArray data = file.readAll();
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
  if (doc.isNull() || !doc.isArray())
  {
    qWarning("[Backend] hints.json parse error: %s", qPrintable(parseError.errorString()));
    initFallbackHintDatabase();
    return;
  }

  const QJsonArray arr = doc.array();
  m_hints.reserve(arr.size());
  for (const auto &val : arr)
  {
    if (!val.isObject())
      continue;
    const QJsonObject obj = val.toObject();
    HintData h;
    h.id = obj.value(QLatin1String("id")).toString();
    h.text = obj.value(QLatin1String("text")).toString();
    h.weight = obj.value(QLatin1String("weight")).toInt(1);
    h.documentationLink = obj.value(QLatin1String("documentation_link")).toString();
    m_hints.append(h);
  }

  m_currentHintIndex = -1;
  qInfo("[Backend] Loaded %lld hints from hints.json", qlonglong(m_hints.size()));
}

void BackendContext::initFallbackHintDatabase()
{
  // 内置最小提示集（当 JSON 加载失败时的兜底）
  auto add = [this](const QString &id, const QString &text, int weight, const QString &docLink)
  {
    HintData h;
    h.id = id;
    h.text = text;
    h.weight = weight;
    h.documentationLink = docLink;
    m_hints.append(h);
  };

  add(QStringLiteral("hint_layer_height"),
      tr("层高越小打印越精细，但耗时越长。常用范围: 0.1mm - 0.3mm。"),
      10, QStringLiteral("https://github.com/SoftFever/OrcaSlicer/wiki/Layer-height"));
  add(QStringLiteral("hint_infill"),
      tr("填充密度影响模型强度和重量。20% 适合大多数场景，100% 为实心。"),
      10, QStringLiteral("https://github.com/SoftFever/OrcaSlicer/wiki/Infill"));
  add(QStringLiteral("hint_support"),
      tr("悬空角度超过 45° 的部分需要支撑。合理使用支撑可以提升打印质量。"),
      8, QStringLiteral("https://github.com/SoftFever/OrcaSlicer/wiki/Supports"));
  add(QStringLiteral("hint_speed"),
      tr("打印速度越快效率越高，但可能影响表面质量。建议先慢后快测试。"),
      7, {});
  add(QStringLiteral("hint_brims"),
      tr("Brim（裙边）可以增加模型与热床的附着力，防止翘边。"),
      6, {});

  m_currentHintIndex = -1;
}

int BackendContext::selectNextHint(bool random)
{
  if (m_hints.isEmpty())
    return -1;

  // 对齐上游 HintDatabase::get_next_hint_id — 加权随机选择未显示提示
  QVector<int> candidates;
  int totalWeight = 0;
  for (int i = 0; i < m_hints.size(); ++i)
  {
    if (!m_displayedHintIds.contains(m_hints[i].id))
    {
      candidates.append(i);
      totalWeight += m_hints[i].weight;
    }
  }

  // 所有提示都已显示，重置
  if (candidates.isEmpty())
  {
    m_displayedHintIds.clear();
    for (int i = 0; i < m_hints.size(); ++i)
    {
      candidates.append(i);
      totalWeight += m_hints[i].weight;
    }
  }

  if (candidates.isEmpty())
    return 0;

  if (random && totalWeight > 0)
  {
    // 加权随机选择
    int r = QRandomGenerator::global()->bounded(totalWeight);
    int cumulative = 0;
    for (int idx : candidates)
    {
      cumulative += m_hints[idx].weight;
      if (r < cumulative)
        return idx;
    }
    return candidates.last();
  }

  // 顺序选择
  return (m_currentHintIndex + 1) % m_hints.size();
}

void BackendContext::postHint()
{
  if (!m_hintsEnabled || m_hints.isEmpty())
    return;

  const int idx = selectNextHint(true);
  if (idx < 0 || idx >= m_hints.size())
    return;

  m_currentHintIndex = idx;
  m_displayedHintIds.insert(m_hints[idx].id);

  NotificationEntry entry;
  entry.type = NotiTypeDidYouKnowHint;
  entry.severity = NotiHint;
  entry.title = tr("你知道吗");
  entry.hintIndex = idx;
  entry.message = translatedHint(idx);
  entry.persistent = true;
  entry.timestamp = QDateTime::currentDateTime();
  entry.hintHasPrev = (m_currentHintIndex > 0 || m_displayedHintIds.size() > 1);
  entry.hintHasNext = true;

  // Phase 240 (NOTI-01): a new hint replaces the live hint entry (upstream
  // keeps at most one HintNotification). Non-hint notifications stay
  // visible (stacked surface).
  pushNotificationEntry(entry, /*dedupByTypeOnly=*/true);
  emit dailyTipChanged();
}

void BackendContext::showDailyTip()
{
  // Navigate the shared cursor without posting a new notification.
  nextHint();
}

void BackendContext::nextHint()
{
  const int idx = selectNextHint(true);
  if (idx < 0 || idx >= m_hints.size())
    return;

  m_currentHintIndex = idx;
  m_displayedHintIds.insert(m_hints[idx].id);
  refreshLocalizedNotifications(true);
  emit dailyTipChanged();
}

void BackendContext::prevHint()
{
  if (m_hints.isEmpty() || m_currentHintIndex < 0)
    return;
  m_currentHintIndex = (m_currentHintIndex - 1 + m_hints.size()) % m_hints.size();
  refreshLocalizedNotifications(true);
  emit dailyTipChanged();
}

int BackendContext::hintCount() const
{
  return m_hints.size();
}

int BackendContext::currentHintIndex() const
{
  return m_currentHintIndex;
}

QString BackendContext::translatedHint(int index) const
{
  if (index < 0 || index >= m_hints.size())
    return {};
  return QCoreApplication::translate("DailyTips", m_hints.at(index).text.toUtf8().constData());
}

QString BackendContext::currentHintText() const
{
  return translatedHint(m_currentHintIndex);
}

void BackendContext::refreshLocalizedNotifications(bool navigating)
{
  // Home, Help and live toasts share a cursor. Archived hints keep their
  // own identities and are retranslated without changing the unread count.
  const auto refresh = [this, navigating](auto &entries) {
    bool changed = false;
    for (auto &entry : entries) {
      if (!navigating && !entry.validationSource.isEmpty()) {
        entry.title = tr("验证警告");
        entry.message = SliceService::translatedValidationWarning(entry.validationSource);
        changed = true;
        continue;
      }
      if (!navigating && entry.type == NotiTypeSlicingProgress && entry.showPreviewButton) {
        entry.title = tr("切片完成");
        entry.message = tr("切片已完成，可以预览或导出 G-code");
        changed = true;
        continue;
      }
      if (entry.type != NotiTypeDidYouKnowHint || entry.hintIndex < 0)
        continue;
      if (navigating)
        entry.hintIndex = m_currentHintIndex;
      entry.message = translatedHint(entry.hintIndex);
      entry.title = tr("你知道吗");
      changed = true;
    }
    return changed;
  };
  if (refresh(m_activeNotifications)) {
    syncCurrentNotificationFromStack();
    emit errorChanged();
  }
  refresh(m_notificationQueue);
  if (!navigating) {
    if (refresh(m_notificationHistory))
      emit historyChanged();
  }
}

QString BackendContext::currentHintHypertext() const
{
  if (m_currentHintIndex >= 0 && m_currentHintIndex < m_hints.size())
    return m_hints[m_currentHintIndex].hypertext;
  return {};
}

QString BackendContext::currentHintFollowText() const
{
  if (m_currentHintIndex >= 0 && m_currentHintIndex < m_hints.size())
    return m_hints[m_currentHintIndex].followText;
  return {};
}

bool BackendContext::currentHintHasDocumentationLink() const
{
  if (m_currentHintIndex >= 0 && m_currentHintIndex < m_hints.size())
    return !m_hints[m_currentHintIndex].documentationLink.isEmpty();
  return false;
}

bool BackendContext::openHintDocumentation() const
{
  // 对齐上游 HintNotification hypertext_type=documentation 链接点击
  if (m_currentHintIndex < 0 || m_currentHintIndex >= m_hints.size())
    return false;
  const QString link = m_hints[m_currentHintIndex].documentationLink;
  if (link.isEmpty())
    return false;
  return QDesktopServices::openUrl(QUrl(link));
}

QString BackendContext::lastErrorMessage() const { return lastErrorMessage_; }
int BackendContext::lastErrorSeverity() const { return lastErrorSeverity_; }
QString BackendContext::lastErrorTitle() const { return lastErrorTitle_; }
int BackendContext::notiInfo() const { return static_cast<int>(NotiInfo); }
int BackendContext::notiSuccess() const { return static_cast<int>(NotiSuccess); }
int BackendContext::notiWarning() const { return static_cast<int>(NotiWarning); }
int BackendContext::notiError() const { return static_cast<int>(NotiError); }
int BackendContext::notiSeriousWarning() const { return static_cast<int>(NotiSeriousWarning); }

// ------- 通知中心实现（对齐上游 notification_manager） -------

int BackendContext::historyCount() const
{
  return m_notificationHistory.size();
}

int BackendContext::unreadHistoryCount() const
{
  return m_unreadHistoryCount;
}

QVariantList BackendContext::notificationHistory() const
{
  // NOTI-02: QVariantList (same pattern as notificationStack) so the
  // NotificationCenter ListView resets on every historyChanged. The previous
  // count + index-accessor model left stale rows whenever the list was
  // reordered (importance sort) or trimmed at the cap without a count change.
  QVariantList list;
  list.reserve(m_notificationHistory.size());
  for (const NotificationEntry &entry : std::as_const(m_notificationHistory))
  {
    QVariantMap map;
    map.insert(QStringLiteral("id"), entry.id);
    map.insert(QStringLiteral("message"), entry.message);
    map.insert(QStringLiteral("title"), entry.title);
    map.insert(QStringLiteral("severity"), entry.severity);
    list.append(map);
  }
  return list;
}

void BackendContext::removeHistoryById(int id)
{
  // NOTI-02: per-entry removal (upstream every PopNotification owns a close
  // button that calls PopNotification::close(), NotificationManager.cpp:861-864).
  for (int i = 0; i < m_notificationHistory.size(); ++i)
  {
    if (m_notificationHistory[i].id != id)
      continue;
    m_notificationHistory.removeAt(i);
    // The unread tally has no per-entry read flag; dropping a row consumes
    // one tally so the header badge cannot outlive its rows.
    if (m_unreadHistoryCount > 0)
      --m_unreadHistoryCount;
    emit historyChanged();
    return;
  }
}

void BackendContext::clearHistory()
{
  m_notificationHistory.clear();
  m_unreadHistoryCount = 0;
  emit historyChanged();
}

void BackendContext::markHistoryRead()
{
  m_unreadHistoryCount = 0;
  emit historyChanged();
}

void BackendContext::setNotificationsEnabled(bool v)
{
  if (m_notificationsEnabled == v)
    return;
  m_notificationsEnabled = v;
  emit settingsChanged();
}

void BackendContext::setHintsEnabled(bool v)
{
  // Persist through SettingsViewModel (QSettings "hintsEnabled"), which then
  // fans back out to this member via its settingsChanged sync. QML calls this
  // directly (ErrorToast "don't show again"), so it must be a real
  // Q_INVOKABLE and must survive a restart -- not just update the local flag.
  const bool changed = m_hintsEnabled != v;
  if (settingsViewModel_)
    settingsViewModel_->setHintsEnabled(v);
  if (m_hintsEnabled != v)
    m_hintsEnabled = v;
  // The settings sync above already moved m_hintsEnabled to v, so compare
  // against the pre-call value or the notify would be swallowed.
  if (changed)
    emit settingsChanged();
}

void BackendContext::setAutoDismissSec(int sec)
{
  sec = qBound(2, sec, 30);
  if (m_autoDismissSec == sec)
    return;
  m_autoDismissSec = sec;
  emit settingsChanged();
}

void BackendContext::setShowProgressNotifications(bool v)
{
  if (m_showProgressNotifications == v)
    return;
  m_showProgressNotifications = v;
  emit settingsChanged();
}


namespace OWzx
{

NotificationViewModel::NotificationViewModel(BackendContext *backend, QObject *parent)
    : QObject(parent)
    , m_backend(backend)
{
  if (m_backend) {
    connect(m_backend, &BackendContext::errorChanged, this, &NotificationViewModel::errorChanged);
    connect(m_backend, &BackendContext::historyChanged, this, &NotificationViewModel::historyChanged);
    connect(m_backend, &BackendContext::dailyTipChanged, this, &NotificationViewModel::dailyTipChanged);
  }
}

QVariantList NotificationViewModel::notificationStack() const { return m_backend ? m_backend->notificationStack() : QVariantList{}; }
int NotificationViewModel::pendingNotificationCount() const { return m_backend ? m_backend->pendingNotificationCount() : 0; }
QString NotificationViewModel::lastErrorMessage() const { return m_backend ? m_backend->lastErrorMessage() : QString{}; }
int NotificationViewModel::lastErrorSeverity() const { return m_backend ? m_backend->lastErrorSeverity() : 0; }
QString NotificationViewModel::lastErrorTitle() const { return m_backend ? m_backend->lastErrorTitle() : QString{}; }
int NotificationViewModel::historyCount() const { return m_backend ? m_backend->historyCount() : 0; }
int NotificationViewModel::unreadHistoryCount() const { return m_backend ? m_backend->unreadHistoryCount() : 0; }
QVariantList NotificationViewModel::notificationHistory() const { return m_backend ? m_backend->notificationHistory() : QVariantList{}; }
int NotificationViewModel::hintCount() const { return m_backend ? m_backend->hintCount() : 0; }
int NotificationViewModel::currentHintIndex() const { return m_backend ? m_backend->currentHintIndex() : -1; }
QString NotificationViewModel::currentHintText() const { return m_backend ? m_backend->currentHintText() : QString{}; }
QString NotificationViewModel::currentHintHypertext() const { return m_backend ? m_backend->currentHintHypertext() : QString{}; }
QString NotificationViewModel::currentHintFollowText() const { return m_backend ? m_backend->currentHintFollowText() : QString{}; }
bool NotificationViewModel::currentHintHasDocumentationLink() const { return m_backend && m_backend->currentHintHasDocumentationLink(); }

void NotificationViewModel::postError(const QString &message, int severity) { if (m_backend) m_backend->postError(message, severity); }
void NotificationViewModel::postNotification(const QString &message, const QString &title, int severity) { if (m_backend) m_backend->postNotification(message, title, severity); }
void NotificationViewModel::dismissNotification() { if (m_backend) m_backend->dismissNotification(); }
void NotificationViewModel::dismissNotificationById(int id) { if (m_backend) m_backend->dismissNotificationById(id); }
void NotificationViewModel::clearHistory() { if (m_backend) m_backend->clearHistory(); }
void NotificationViewModel::markHistoryRead() { if (m_backend) m_backend->markHistoryRead(); }
void NotificationViewModel::nextHint() { if (m_backend) m_backend->nextHint(); }
void NotificationViewModel::prevHint() { if (m_backend) m_backend->prevHint(); }
bool NotificationViewModel::openHintDocumentation() const { return m_backend && m_backend->openHintDocumentation(); }

} // namespace OWzx
