#pragma once

#include "core/ai/LocalAiStore.h"

#include <QFutureWatcher>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QProcess>
#include <functional>
#include <memory>

namespace OWzx {

// Owns only the private model store and the child it starts. A pre-existing
// user daemon is read-only, including on cancel, switch and uninstall.
class LocalAiViewModel final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString pendingEngine READ pendingEngine NOTIFY engineChanged)
  Q_PROPERTY(bool installingEngine READ installingEngine NOTIFY engineChanged)
  Q_PROPERTY(bool engineInstallSupported READ engineInstallSupported CONSTANT)
  Q_PROPERTY(QStringList models READ models CONSTANT)
  Q_PROPERTY(QStringList labels READ labels CONSTANT)
  Q_PROPERTY(bool needsRuntime READ needsRuntime NOTIFY changed)
  Q_PROPERTY(QString status READ status NOTIFY changed)
  Q_PROPERTY(bool ready READ ready NOTIFY changed)
  Q_PROPERTY(bool busy READ busy NOTIFY changed)
  Q_PROPERTY(bool canDownload READ canDownload NOTIFY changed)
  Q_PROPERTY(bool canRemove READ canRemove NOTIFY changed)
  Q_PROPERTY(bool installingCad READ installingCad NOTIFY changed)
  Q_PROPERTY(bool canCancel READ canCancel NOTIFY changed)
  Q_PROPERTY(bool cadReady READ cadReady NOTIFY cadChanged)
  Q_PROPERTY(bool checkingCad READ checkingCad NOTIFY cadChanged)
  Q_PROPERTY(bool canInstallCad READ canInstallCad CONSTANT)
  Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
  Q_PROPERTY(QString progressLabel READ progressLabel NOTIFY progressChanged)
public:
  using CadInstaller = decltype(&LocalAi::installCad);
  explicit LocalAiViewModel(const QString &runner, QObject *parent = nullptr,
                            QString root = LocalAi::defaultRoot(), quint16 sharedPort = 11434,
                            CadInstaller installCadJob = &LocalAi::installCad);
  ~LocalAiViewModel() override;
  QStringList models() const;
  QStringList labels() const;
  bool needsRuntime() const { return LocalAi::executable(root_).isEmpty(); }
  void select(const QString &name);
  QString endpoint() const { return endpoint_; }
  QString status() const;
  bool ready() const { return !endpoint_.isEmpty(); }
  bool busy() const { return checking_ || operation_ != None || stopping_ || verifyingInstall_ != None; }
  bool canDownload() const {
    return !busy() && model_.valid() && !ready() && child_.state() == QProcess::NotRunning;
  }
  bool installingCad() const { return operation_ == Cad; }
  bool canRemove() const { return !busy() && owned_; }
  bool canCancel() const { return verifyingInstall_ != None || (operation_ != None && operation_ != Remove); }
  bool cadReady() const { return cadReady_; }
  bool checkingCad() const { return checkingCad_; }
  bool canInstallCad() const;
  double progress() const { return worker_.progressValue() / 1000.0; }
  QString progressLabel() const { return worker_.progressText(); }

  using Ready = std::function<void(const QString &)>;
  void ensureEngine(const QString &engine, Ready done);
  QString pendingEngine() const { return pendingEngine_; }
  bool installingEngine() const { return installingEngine_; }
  bool engineInstallSupported() const;
  Q_INVOKABLE void answerEngine(bool install);
  Q_INVOKABLE void refresh();
  Q_INVOKABLE void download();
  Q_INVOKABLE void cancel();
  Q_INVOKABLE void removeModel();
  Q_INVOKABLE void installCad();
signals:
  void changed();
  void progressChanged();
  void cadChanged();
  void engineChanged();
  void reconstructionChanged();
  void endpointChanged();
private:
  enum Operation { None, Install, Remove, Cad, Three, Reconstruction };
  enum class State {
    Inactive, Checking, Missing, Partial, Shared, Local, TimedOut, Exited,
    Cancelled, StorageError, Locked, CadFailed, CadInstalled, Error
  };
  void checkThree();
  QString requestedEngine_;
  void finishEngine(const QString &error);
  void offerEngine(const QString &engine);
  Ready engineDone_;
  QString pendingEngine_;
  bool installingEngine_ = false;
  QFutureWatcher<bool> threeProbe_;
  bool checkingThree_ = false;
  void invalidate();
  void inspect();
  void probe(quint16 port, bool shared, int tries = 0);
  void launch();
  void setEndpoint(const QString &endpoint);
  void settle(State state, const QString &endpoint = {});
  bool lock();
  void checkCad();
  void run(Operation op);
  void finished();
  void stopChild();

  const QString runner_;
  const QString root_;
  const quint16 sharedPort_;
  const CadInstaller installCadJob_;
  LocalAi::Model model_;
  State state_ = State::Inactive;
  QString error_;
  QString endpoint_;
  bool owned_ = false;
  bool checking_ = false;
  bool stopping_ = false;
  bool cadReady_ = false;
  bool checkingCad_ = false;
  bool probeTimedOut_ = false;
  Operation verifyingInstall_ = None;
  bool cancelRequested_ = false;
  quint64 stopToken_ = 0;
  bool resetPending_ = false;
  Operation operation_ = None;
  quint64 epoch_ = 0;
  QNetworkAccessManager network_;
  QPointer<QNetworkReply> probe_;
  QProcess child_;
  std::unique_ptr<QLockFile> lock_;
  QFutureWatcher<QString> worker_;
  QFutureWatcher<bool> cadProbe_;
};

} // namespace OWzx
