// BackendContext adapter for the release update check: startup-probe
// scheduling, result composition, and the manual-entry delegation. The real
// query lives in OWzx::UpdateCheckService (core/services) so the startup
// probe and every manual entry reuse one query and one result management.
//
// Upstream anchors (pinned 40c05129):
//   - startup probe: GUI_App.cpp:1145-1152 - CallAfter after the main frame
//     is up: check_new_version_sf() with by_user=0 (silent unless an update
//     is available),
//   - manual entry: MainFrame.cpp:2950-2953 - Help > Check for Updates,
//     check_new_version_sf(true, 1) (a visible answer on every finished
//     query),
//   - result selection/visibility: GUI_App.cpp:6648-6758.
#include "BackendContext.h"

#include "core/services/UpdateCheckService.h"
#include "core/viewmodels/SettingsViewModel.h"

#include <buildinfo.h>
#include <QDebug>
#include <QTimer>

void BackendContext::initUpdateChecks()
{
  updateCheckService_ = new OWzx::UpdateCheckService(this);
  // The channel is the live preference; the service captures it per request,
  // so a mid-flight switch cannot re-map the late callback.
  updateCheckService_->setChannelProvider([this]() {
    return static_cast<OWzx::UpdateChannel>(
        qBound(0, settingsViewModel_->updateChannel(), 2));
  });
  connect(updateCheckService_, &OWzx::UpdateCheckService::checkRunningChanged, this,
          &BackendContext::updateCheckRunningChanged);
  connect(updateCheckService_, &OWzx::UpdateCheckService::checkFinished, this,
          [this](bool ok, bool byUser, bool available, bool chosenPrerelease,
                 const QString &version, const QString &url, const QString &error) {
            Q_UNUSED(url);
            // Visibility contract (upstream by_user semantics): a manual
            // check always answers; the startup probe only surfaces an
            // available update. Failures on the startup path stay logged
            // (upstream on_error logs without a dialog, GUI_App.cpp:6651-6655).
            if (!ok) {
              qWarning() << "[Backend] update check failed:" << error;
              if (!byUser)
                return;
              const QString title = tr("检查更新");
              const QString message = error == QLatin1String(OWzx::kUnparseableFeedError)
                  ? tr("更新服务器返回了无法解析的数据")
                  : tr("更新检查失败：%1").arg(error);
              postNotification(message, title, NotiError);
              emit updateCheckFinished(false, false, message);
              return;
            }
            QString message;
            if (available) {
              // The prerelease marker is derived from the finished query's
              // chosen release, never from a static feed-state claim: a
              // beta/dev check that fell back to a full release presents the
              // plain message. Both versions are named so a dev-default build
              // finding a release-line tag shows the line difference instead
              // of implying a same-line compatible upgrade.
              message = chosenPrerelease
                  ? tr("发现新版本 %1（预发布，当前版本 %2），请到项目发布页下载。")
                        .arg(version, updateCheckService_->localVersion())
                  : tr("发现新版本 %1（当前版本 %2），请到项目发布页下载。")
                        .arg(version, updateCheckService_->localVersion());
            } else if (version.isEmpty())
              message = tr("发布源暂无可比较的版本。");
            else
              message =
                  tr("当前已是最新版本（%1）。").arg(updateCheckService_->localVersion());
            if (available || byUser) {
              postNotification(message, tr("检查更新"), NotiInfo);
              emit updateCheckFinished(true, available, message);
            } else {
              qDebug() << "[Backend] startup update check: no newer release for the"
                          " selected channel";
            }
          });
}

void BackendContext::scheduleStartupUpdateCheck()
{
  QTimer::singleShot(0, this, [this]() {
    if (settingsViewModel_->checkUpdates() && !updateCheckRunning())
      updateCheckService_->checkForUpdates(/*byUser=*/false);
  });
}

bool BackendContext::updateCheckRunning() const
{
  return updateCheckService_ && updateCheckService_->checkRunning();
}

QString BackendContext::appVersion() const
{
  return QString::fromLatin1(OWZX_VERSION);
}

void BackendContext::checkForUpdates()
{
  // Upstream Help > Check for Update (MainFrame.cpp:2950-2953): an explicit
  // by-user round trip. While the startup probe is still in flight this
  // upgrades the pending query instead of firing a second one.
  updateCheckService_->checkForUpdates(/*byUser=*/true);
}
