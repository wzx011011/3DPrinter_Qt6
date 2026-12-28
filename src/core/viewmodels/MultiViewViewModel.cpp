#include "MultiViewViewModel.h"
#include "core/services/ProjectService.h"
#include "core/viewmodels/EditorViewModel.h"
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QStandardPaths>
#include <QtConcurrentRun>
#include <algorithm>

namespace OWzx
{
MultiViewViewModel::MultiViewViewModel(ProjectService *project, EditorViewModel *editor, QObject *parent)
    : QObject(parent), project_(project), editor_(editor)
{
}

MultiViewViewModel::~MultiViewViewModel()
{
  cancelFit();
  if (fit_) {
    fit_->disconnect(this);
    fit_->waitForFinished();
    fit_ = nullptr;
  }
  if (opWatcher_) {
    opWatcher_->disconnect(this);
    opWatcher_->waitForFinished();
    opWatcher_ = nullptr;
  }
}

void MultiViewViewModel::setVehicleMode(bool enabled)
{
  if (busy_ || enabled == vehicleMode_)
    return;
  vehicleMode_ = enabled;
  clearResults();
  error_.clear();
  message_.clear();
  emit changed();
}

void MultiViewViewModel::setUseTemplate(bool enabled)
{
  if (busy_ || !vehicleMode_ || enabled == useTemplate())
    return;
  source_ = enabled ? VehicleFit::Source::ZeekrTemplate : VehicleFit::Source::Elevations;
  clearResults();
  error_.clear();
  message_.clear();
  emit changed();
}

QList<QUrl> MultiViewViewModel::comparisons() const
{
  if (!vehicleMode_ || activeAsset().master.isEmpty())
    return {};
  const QDir dir = QFileInfo(activeAsset().master).absoluteDir();
  QList<QUrl> urls;
  for (const char *file : {"before.png", "after.png", "front.png", "side.png", "rear.png"})
    urls.append(QUrl::fromLocalFile(dir.filePath(file)));
  return urls;
}

void MultiViewViewModel::revealResult()
{
  if (!busy_ && !activeAsset().master.isEmpty())
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(activeAsset().master).absolutePath()));
}

void MultiViewViewModel::clearResults()
{
  external_ = {};
  local_ = {};
  reviewed_ = {};
  showReview_ = false;
}

const MultiView::Result &MultiViewViewModel::activeAsset() const
{
  if (!vehicleMode_)
    return external_;
  return showReview_ ? reviewed_.asset : local_.asset;
}

QString MultiViewViewModel::message() const
{
  if (!vehicleMode_ || activeAsset().master.isEmpty())
    return message_;
  const auto percent = [](double n) { return QLocale().toString(n * 100, 'f', 2); };
  if (showReview_)
    return tr("Max 调整 %1 项 · 轮廓 IoU 本地 %2% / 精修 %3%")
        .arg(reviewed_.adjustments).arg(percent(local_.after), percent(reviewed_.after));
  return tr("四视图轮廓 IoU  %1% → %2%").arg(percent(local_.before), percent(local_.after))
      + "   ·   " + (local_.chosen == 0 ? tr("保留初版")
                       : tr("选用第 %1 轮，共 %2 轮").arg(local_.chosen).arg(local_.attempts));
}

void MultiViewViewModel::configureReview(bool available, const QString &cliPath)
{
  if (maxAvailable_ == available && cliPath_ == cliPath)
    return;
  if (reviewStop_)
    cancelFit();
  maxAvailable_ = available;
  cliPath_ = cliPath;
  emit changed();
}

void MultiViewViewModel::setShowReview(bool show)
{
  if (busy_ || !hasReview() || show == showReview_)
    return;
  showReview_ = show;
  error_.clear();
  emit changed();
}

void MultiViewViewModel::refineWithMax()
{
  if (busy_ || !complete() || !vehicleMode_ || useTemplate() ||
      hasReview() || local_.asset.master.isEmpty())
    return;
  if (!maxAvailable_) {
    error_ = tr("请在偏好设置中启用 AI 助手并选择 Codex CLI 和 gpt-6.3-astra。");
    emit changed();
    return;
  }
  reviewStop_ = std::make_shared<std::atomic_bool>(false);
  startFit({local_, cliPath_, reviewStop_});
}

void MultiViewViewModel::fitVehicle()
{
  if (busy_ || !complete() || !vehicleMode_)
    return;
  clearResults();
  startFit({});
}

void MultiViewViewModel::startFit(VehicleFit::ReviewInput input)
{
  const auto base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  message_.clear();
  error_.clear();
  busy_ = true;
  auto *watcher = new QFutureWatcher<VehicleFit::Result>(this);
  fit_ = watcher;
  connect(watcher, &QFutureWatcherBase::progressTextChanged, this, [this, watcher](const QString &text) {
    if (fit_ == watcher && !watcher->isCanceled()) {
      fitProgress_ = text;
      emit fitProgressChanged();
    }
  });
  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, review = input.requested()] {
    watcher->deleteLater();
    if (fit_ != watcher)
      return;
    busy_ = false;
    fit_ = nullptr;
    fitProgress_.clear();
    reviewStop_.reset();
    if (!watcher->isCanceled()) {
      const auto result = watcher->result();
      error_ = result.asset.error;
      if (error_.isEmpty()) {
        (review ? reviewed_ : local_) = result;
        showReview_ = review;
      }
    }
    emit fitProgressChanged();
    emit changed();
  });
  watcher->setFuture(QtConcurrent::run(&VehicleFit::generate, views_, base.isEmpty() ? base : base + "/MultiView",
                                       source_, std::move(input)));
  emit changed();
}

void MultiViewViewModel::cancelFit()
{
  if (reviewStop_)
    reviewStop_->store(true);
  if (fit_)
    fit_->cancel();
}

void MultiViewViewModel::reset()
{
  if (busy_)
    return;
  views_ = {};
  thumbs_.fill(QString());
  clearResults();
  message_.clear();
  error_.clear();
  emit changed();
}
void MultiViewViewModel::selectView(int slot, const QUrl &url)
{
  if (busy_ || slot < 0 || slot >= 4)
    return;
  clearResults();
  views_[slot].clear();
  thumbs_[slot].clear();
  run(Select, slot, [url] { return MultiView::readView(url.toLocalFile()); });
}
void MultiViewViewModel::exportTask(const QUrl &parent)
{
  if (busy_ || vehicleMode_ || !complete())
    return;
  run(Export, 0, [parent, views = views_] { return MultiView::exportTask(parent.toLocalFile(), views); });
}
void MultiViewViewModel::readResult(const QUrl &folder)
{
  if (busy_ || vehicleMode_)
    return;
  clearResults();
  const auto base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  run(Read, 0, [folder, views = views_, base] {
    return MultiView::importResult(folder.toLocalFile(), views, base.isEmpty() ? base : base + "/MultiView");
  });
}
void MultiViewViewModel::run(Operation op, int slot, std::function<MultiView::Result()> job)
{
  busy_ = true;
  message_.clear();
  error_.clear();
  emit changed();
  auto *watcher = new QFutureWatcher<MultiView::Result>(this);
  opWatcher_ = watcher;
  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, op, slot] {
    auto result = watcher->result();
    watcher->deleteLater();
    if (opWatcher_ == watcher)
      opWatcher_ = nullptr;
    busy_ = false;
    error_ = result.error;
    if (error_.isEmpty()) {
      if (op == Select) {
        if (std::find(views_.begin(), views_.end(), result.png) != views_.end())
          error_ = tr("请为每个方向选择不同的图片。");
        else {
          views_[slot] = result.png;
          thumbs_[slot] = result.thumbnail;
        }
      } else if (op == Export) {
        message_ = tr("任务已导出到 %1").arg(result.path);
      } else {
        external_ = result;
        message_ = tr("已校验 120 mm 打印件，原始 GLB 保存在 %1").arg(activeAsset().master);
      }
    }
    emit changed();
  });
  watcher->setFuture(QtConcurrent::run(std::move(job)));
}
void MultiViewViewModel::place()
{
  if (busy_ || activeAsset().path.isEmpty())
    return;
  if (project_->loading()) {
    error_ = tr("当前无法导入，请等待其他操作完成。");
    emit changed();
    return;
  }
  busy_ = true;
  error_.clear();
  // Bind before loadFile emits any state notifications. Never leave this
  // observer attached if the service rejects the import synchronously.
  const auto completion = connect(
      project_, &ProjectService::loadFinished, this,
      [this](bool ok, const QString &message) {
        busy_ = false;
        if (ok) {
          clearResults();
          message_.clear();
          emit placed();
        } else
          error_ = message;
        emit changed();
      },
      Qt::SingleShotConnection);
  const QString path = activeAsset().path;
  if (!editor_->loadFile(path)) {
    disconnect(completion);
    busy_ = false;
    error_ = project_->lastError();
    if (error_.isEmpty())
      error_ = tr("当前无法导入，请等待其他操作完成。");
  }
  emit changed();
}
} // namespace OWzx
