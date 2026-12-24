#include "AutoSliceController.h"

#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/viewmodels/EditorViewModel.h"

AutoSliceController::AutoSliceController(EditorViewModel *editor, ProjectService *project,
                                         SliceService *slice, QObject *parent)
    : QObject(parent), editor_(editor), project_(project), slice_(slice)
{
  timer_.setSingleShot(true);
  timer_.setTimerType(Qt::PreciseTimer);
  connect(&timer_, &QTimer::timeout, this, &AutoSliceController::dispatch);
  connect(editor_, &EditorViewModel::sliceInputsEdited, this, &AutoSliceController::edited);
  connect(editor_, &EditorViewModel::sliceInteractionFinished, this, &AutoSliceController::arm);
  connect(slice_, &SliceService::sliceCancelRequested, this, &AutoSliceController::clearPending);
  connect(slice_, &SliceService::sliceResultsInvalidated, this, [this](int key) {
    // A project reset can reuse a print index. An actual edit re-arms after invalidation.
    if (key < 0 || key == pendingKey_)
      clearPending();
  });
  connect(slice_, &SliceService::slicingChanged, this, [this] {
    if (slice_->slicing()) {
      // A manual dispatch during the debounce takes precedence.
      clearPending();
    } else if (pendingKey_ >= 0 && !timer_.isActive() && !editor_->sliceInteractionActive()) {
      // A cancelled worker has drained. Never dispatch recursively from its terminal signals.
      timer_.start(0);
    }
  });
  connect(project_, &ProjectService::plateSelectionChanged, this, [this] {
    // A plate notification can also be emitted without a switch. A superseded
    // request has no live token, but its replacement may already be pending.
    if (pendingKey_ >= 0 && pendingKey_ != currentKey())
      clearPending();
    if (slice_->automaticSlice() && slice_->slicing()) {
      const auto active = slice_->activeSlicePlateIndices();
      if (!active.isEmpty() && !active.contains(project_->currentPlateIndex()))
        cancelBackground();
    }
  });
  connect(project_, &ProjectService::loadingChanged, this, [this] {
    if (project_->loadInFlight())
      cancelBackground();
  });
}

int AutoSliceController::currentKey() const
{
  const int index = project_->currentPlateIndex();
  return index < 0 ? -1 : project_->platePrintIndex(index);
}

void AutoSliceController::configure(bool enabled, int delayMs)
{
  if (enabled_ == enabled && delayMs_ == delayMs)
    return;
  enabled_ = enabled;
  delayMs_ = delayMs;
  if (!enabled_)
    cancelBackground();
  else
    arm();
}

void AutoSliceController::clearPending()
{
  timer_.stop();
  pendingKey_ = -1;
}

void AutoSliceController::cancelBackground()
{
  clearPending();
  if (slice_->slicing() && slice_->automaticSlice())
    slice_->cancelSlice();
}

void AutoSliceController::edited(int plateIndex)
{
  if (!enabled_ || project_->loadInFlight() || editor_->importing()
      || (plateIndex >= 0 && plateIndex != project_->currentPlateIndex()))
    return;
  pendingKey_ = currentKey();
  arm();
}

void AutoSliceController::arm()
{
  timer_.stop();
  if (pendingKey_ >= 0 && !editor_->sliceInteractionActive())
    timer_.start(delayMs_);
}

void AutoSliceController::dispatch()
{
  if (!enabled_ || pendingKey_ < 0 || pendingKey_ != currentKey()
      || project_->loadInFlight() || slice_->calibrationArmed()) {
    clearPending();
    return;
  }
  if (editor_->sliceInteractionActive() || slice_->slicing())
    return; // drag end or the worker's drain signal resumes the request
  if (editor_->autoSliceBlocked()) {
    // Other writers (save, arrange, CAD rebuild, export) have distinct completion paths.
    timer_.start(200);
    return;
  }
  clearPending();
  if (!editor_->hasSliceResult() && editor_->canRequestSlice())
    editor_->requestPlateSlice(project_->currentPlateIndex(), false, true);
}
