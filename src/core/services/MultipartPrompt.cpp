#include "MultipartPrompt.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QThread>

MultipartPrompt::MultipartPrompt(QObject *parent)
    : QObject(parent)
{
  if (QCoreApplication *app = QCoreApplication::instance()) {
    connect(app, &QCoreApplication::aboutToQuit, this, [this]() {
      shuttingDown_.store(true);
      cancelPending();
    });
  }
}

MultipartPrompt::~MultipartPrompt()
{
  shuttingDown_.store(true);
  cancelPending();
}

void MultipartPrompt::cancelPending()
{
  {
    QMutexLocker lock(&mutex_);
    if (state_ == State::Pending) {
      state_ = State::Rejected;
      answeredCond_.wakeAll();
    }
  }
  if (active_) {
    active_ = false;
    emit activeChanged();
  }
  emit answered();
}

void MultipartPrompt::setPresenterAttached(bool attached)
{
  if (presenterAttached_.exchange(attached) == attached)
    return;
  emit presenterAttachedChanged();
  // A presenter that goes away mid-question cannot answer any more.
  if (!attached && active_)
    finish(false);
}

bool MultipartPrompt::ask(const QString &fileName, int objectCount)
{
  if (shuttingDown_.load() || !presenterAttached_.load())
    return false;  // teardown / headless / no dialog surface: keep objects separate
  {
    QMutexLocker lock(&mutex_);
    if (state_ == State::Pending)
      return false;  // one dialog at a time; a concurrent import keeps separate
    state_ = State::Pending;
  }

  if (QThread::currentThread() == thread()) {
    // Synchronous import on the GUI thread: modal loop, like ShowModal().
    begin(fileName, objectCount);
    QEventLoop loop;
    connect(this, &MultipartPrompt::answered, &loop, &QEventLoop::quit);
    bool pending = false;
    {
      QMutexLocker lock(&mutex_);
      pending = state_ == State::Pending;
    }
    if (pending)
      loop.exec(QEventLoop::DialogExec);
  } else {
    QMetaObject::invokeMethod(this, [this, fileName, objectCount]() { begin(fileName, objectCount); },
                              Qt::QueuedConnection);
    QMutexLocker lock(&mutex_);
    while (state_ == State::Pending)
      answeredCond_.wait(&mutex_);
  }

  QMutexLocker lock(&mutex_);
  const bool accepted = state_ == State::Accepted;
  state_ = State::Idle;
  return accepted;
}

void MultipartPrompt::begin(const QString &fileName, int objectCount)
{
  {
    // Cancelled (service teardown) before this queued call ran.
    QMutexLocker lock(&mutex_);
    if (state_ != State::Pending)
      return;
  }
  fileName_ = fileName;
  objectCount_ = objectCount;
  active_ = true;
  emit activeChanged();
  if (!presenterAttached_.load()) {
    finish(false);
    return;
  }
  emit dialogRequested();
}

void MultipartPrompt::finish(bool yes)
{
  bool wasPending = false;
  {
    QMutexLocker lock(&mutex_);
    if (state_ == State::Pending) {
      state_ = yes ? State::Accepted : State::Rejected;
      wasPending = true;
      answeredCond_.wakeAll();
    }
  }
  if (active_) {
    active_ = false;
    emit activeChanged();
  }
  if (wasPending)
    emit answered();
}
