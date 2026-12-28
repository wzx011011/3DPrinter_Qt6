#pragma once

#include <QMutex>
#include <QObject>
#include <QString>
#include <QWaitCondition>

#include <atomic>

// Upstream Plater::add_model multi-part confirm (OrcaSlicer Plater.cpp):
// a non-project file whose model looks_like_multipart_object() asks
// "loaded as a single object with multiple parts?" and converts with
// Model::convert_multipart_object on YES. Mirrors the StepMeshPrompt
// blocking pattern: ask() blocks the calling import (nested event loop on
// the GUI thread, wait condition on a worker thread) until the dialog
// answers. Without a presenter (headless runs, tests that do not attach
// one) ask() answers NO immediately — objects stay separate, the safe
// upstream-default-preserving outcome.
class MultipartPrompt : public QObject
{
  Q_OBJECT
  Q_PROPERTY(bool active READ active NOTIFY activeChanged)
  Q_PROPERTY(QString fileName READ fileName NOTIFY activeChanged)
  Q_PROPERTY(int objectCount READ objectCount NOTIFY activeChanged)
  /// Set by the shell once a dialog can be shown.
  Q_PROPERTY(bool presenterAttached READ presenterAttached WRITE setPresenterAttached NOTIFY presenterAttachedChanged)

public:
  explicit MultipartPrompt(QObject *parent = nullptr);
  ~MultipartPrompt() override;

  /// add_model body. Any thread. True only when the user chose YES.
  bool ask(const QString &fileName, int objectCount);
  /// Answers a pending ask() with NO (service teardown).
  void cancelPending();

  bool active() const { return active_; }
  QString fileName() const { return fileName_; }
  int objectCount() const { return objectCount_; }
  bool presenterAttached() const { return presenterAttached_.load(); }
  void setPresenterAttached(bool attached);

  /// YES (true) / NO (false) from the dialog buttons.
  Q_INVOKABLE void finish(bool yes);

signals:
  void activeChanged();
  void presenterAttachedChanged();
  void dialogRequested();
  void answered();

private:
  void begin(const QString &fileName, int objectCount);

  enum class State { Idle, Pending, Accepted, Rejected };

  QMutex mutex_;
  QWaitCondition answeredCond_;
  State state_ = State::Idle;
  bool active_ = false;
  QString fileName_;
  int objectCount_ = 0;
  std::atomic<bool> presenterAttached_{false};
  std::atomic<bool> shuttingDown_{false};
};
