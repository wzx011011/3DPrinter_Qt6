#include "core/viewmodels/Vibe3DViewModel.h"
#include "core/services/VibeQuality.h"
#include <QCoreApplication>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <libslic3r/TriangleMesh.hpp>

namespace OWzx {
struct Vibe3DViewModel::ReviewSession {
  int limit = 1;
  VibeVision::ReviewLoop loop;
  VibeVision::Geometry geometry;
  Draft best;
  QString goal;
};

QString Vibe3DViewModel::reviewProgress() const
{
  if (!review_ || review_->limit == 1) return {};
  return tr("评审 %1 / %2").arg(review_->loop.rounds() + (reviewing_ ? 1 : 0))
                           .arg(review_->limit);
}

void Vibe3DViewModel::reviewAndRevise(bool share)
{
  if (share && canReview() && current()) startReview(1);
}

void Vibe3DViewModel::autoReview(bool share, int rounds)
{
  if (share && canReview() && current() && rounds >= 2 && rounds <= VibeVision::ReviewLoop::maxRounds)
    startReview(rounds);
}

void Vibe3DViewModel::startReview(int rounds)
{
  review_ = std::make_shared<ReviewSession>();
  review_->limit = rounds;
  review_->best = currentDraft();
  review_->goal = currentDraft().intent;
  continueReview();
}

void Vibe3DViewModel::continueReview()
{
  beginDraft(candidateMode(), Fit(candidateFit()));
  reviewing_ = true;
  auto *watch = new QFutureWatcher<VibeVision::Geometry>(this);
  connect(watch, &QFutureWatcherBase::finished, this, [this, watch, ticket=generation_] {
    watch->deleteLater();
    if (ticket != generation_ || !review_ || !current()) return;
    review_->geometry = watch->result();
    if (!review_->geometry.valid) {
      fail(tr("几何检查失败，已保留之前的版本。"));
      return;
    }
    sendReview();
  });
  watch->setFuture(QtConcurrent::run([target=target_, mesh=currentDraft().preview.replacement,
                                      replacement=candidateMode() == 1] {
    return VibeVision::evaluateGeometry(target, mesh, replacement);
  }));
  emit changed();
}

void Vibe3DViewModel::sendReview()
{
  auto cfg = config_;
  cfg.systemPrompt = VibeVision::reviewSystemPrompt();
  const auto &draft = currentDraft();
  const auto &s = target_.selected.mesh->stats();
  const auto text = QStringLiteral("Design goal: %1\nOriginal XYZ %2 x %3 x %4 mm, volume %5 mm^3\nCandidate: %6")
      .arg(review_->goal).arg(s.size.x()).arg(s.size.y()).arg(s.size.z()).arg(s.volume)
      .arg(review_->geometry.measurements());
  auto images = VibeVision::reviewImages(draft.preview.images);
  if (images.size() != 8) return fail(tr("无法预览此部件。"));
  if (selectedFaces()) {
    const auto selected = VibeVision::targetImages(focusViews(),maps_,mask_);
    if (selected.isEmpty()) return fail(tr("无法预览此部件。"));
    images += selected.mid(4);
  }
  submit(cfg,text,images,true);
}

void Vibe3DViewModel::finishReview()
{
  reviewing_ = false;
  const auto result = VibeVision::parseReview(response_);
  if (!result || !review_ || !current() || !ready() || result->prompt.size() > 6000) {
    fail(tr("模型未返回有效的评审结果。"));
    return;
  }
  auto &draft = drafts_[active_];
  draft.review = result->reason.left(1500);
  if (result->score >= 0)
    draft.review.prepend(QStringLiteral("%1/100 · ").arg(result->score));
  const auto summary = review_->geometry.summary();
  if (!summary.isEmpty()) draft.review += "\n" + summary;
  for (const auto &issue : result->issues) draft.review += "\n• " + issue;
  auto prompt = result->prompt;
  if (review_->limit > 1) {
    const auto decision = review_->loop.step(draft.serial, review_->geometry, *result);
    if (decision.bestSerial == draft.serial) review_->best = draft;
    if (decision.revise && review_->loop.rounds() >= review_->limit) {
      endReview(QCoreApplication::translate("VibeQuality", "已达到评审轮数上限。"));
      emit changed();
      return;
    }
    if (!decision.revise) {
      endReview(decision.reason);
      emit changed();
      return;
    }
    prompt = decision.prompt;
  } else if (result->accept) {
    review_.reset();
    pending_ = {};
    busy_ = false;
    emit changed();
    return;
  }
  pending_.intent = review_->goal.right(6000) + QStringLiteral("\nRevision: ") + prompt;
  // A score belongs only to the exact geometry the reviewer saw.
  pending_.review = tr("新版本尚未评审。");
  if (review_->limit == 1) review_.reset();
  // Unwind the previous transport before sending the next turn. A generation
  // belongs to one reviewed draft and is invalidated by Stop or a target change.
  QMetaObject::invokeMethod(this, [this,ticket=generation_] {
    if (generation_ == ticket && busy_ && current()) requestDesign(true);
  }, Qt::QueuedConnection);
}

void Vibe3DViewModel::endReview(const QString &reason)
{
  if (!review_) return;
  // Keep one pinned snapshot even if the mesh budget evicted it from history.
  auto best = std::move(review_->best);
  review_.reset();
  active_ = -1;
  for (int i = 0; i < drafts_.size(); ++i)
    if (drafts_[i].serial == best.serial) active_ = i;
  if (active_ < 0) {
    drafts_.append(std::move(best));
    trimHistory();
    active_ = drafts_.size()-1;
  }
  auto &draft = drafts_[active_];
  if (!reason.isEmpty())
    draft.review = (reason + QStringLiteral("\n") + draft.review).trimmed();
  pose_ = draft.pose;
  mask_ = draft.mask;
  semantic_ = draft.semantic;
  busy_ = false;
  reviewing_ = false;
  pending_ = {};
}
}
