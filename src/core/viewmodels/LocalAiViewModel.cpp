#include "LocalAiViewModel.h"
#include "core/services/VibeReconstruction.h"
#include "core/services/CadSandboxRunner.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QTcpServer>
#include <QTimer>
#include <QTemporaryDir>
#include <QtConcurrent>

namespace OWzx {

LocalAiViewModel::LocalAiViewModel(const QString &runner, QObject *parent, QString root, quint16 sharedPort,
                                     CadInstaller installCadJob)
    : QObject(parent), runner_(runner), root_(std::move(root)), sharedPort_(sharedPort),
      installCadJob_(installCadJob)
{
  network_.setProxy(QNetworkProxy::NoProxy);
  connect(&worker_, &QFutureWatcherBase::progressValueChanged, this, &LocalAiViewModel::progressChanged);
  connect(&worker_, &QFutureWatcherBase::progressTextChanged, this, &LocalAiViewModel::progressChanged);
  connect(&worker_, &QFutureWatcherBase::finished, this, &LocalAiViewModel::finished);
  connect(&threeProbe_, &QFutureWatcherBase::finished, this, [this] {
    checkingThree_ = false;
    if (requestedEngine_ != "threejs") return;
    const bool installed = std::exchange(verifyingInstall_, None) == Three;
    if (threeProbe_.result()) finishEngine({});
    else if (installingEngine_) finishEngine(tr("建模引擎未通过沙箱自检，请重新检测"));
    else offerEngine("threejs");
    if (installed) emit changed();
  });
  connect(&cadProbe_, &QFutureWatcherBase::finished, this, [this] {
    checkingCad_ = false;
    cadReady_ = cadProbe_.result();
    if (verifyingInstall_ == Cad) {
      verifyingInstall_ = None;
      if (!cadReady_) state_ = State::CadFailed;
      else if (ready()) state_ = State::CadInstalled;
      else state_ = owned_ ? State::Partial : State::Missing;
      emit changed();
    }
    if (engineDone_ && requestedEngine_ == "build123d") {
      if (cadReady_) finishEngine({});
      else if (installingEngine_) finishEngine(tr("建模引擎未通过沙箱自检，请重新检测"));
      else offerEngine("build123d");
    }
    emit cadChanged();
  });
  connect(&child_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
    if (e != QProcess::FailedToStart) return;
    stopping_ = false;
    invalidate();
    lock_.reset();
    error_ = child_.errorString();
    settle(State::Error);
  });
  connect(&child_, &QProcess::started, this, [this] {
    if (stopping_) child_.terminate();
  });
  connect(&child_, &QProcess::finished, this, [this] {
    if (stopping_) {
      stopping_ = false;
      if (std::exchange(probeTimedOut_, false)) {
        lock_.reset();
        settle(State::TimedOut);
      } else if (operation_ == Remove && resetPending_) {
        operation_ = None;
        resetPending_ = false;
        inspect();
      } else if (operation_ == Remove) run(Remove);
      else inspect();
      return;
    }
    invalidate();
    lock_.reset();
    settle(State::Exited);
  });
}

LocalAiViewModel::~LocalAiViewModel()
{
  child_.disconnect(this);
  if (probe_) probe_->disconnect(this);
  worker_.cancel();
  if (child_.state() != QProcess::NotRunning) {
    child_.terminate();
    if (!child_.waitForFinished(2500)) {
      child_.kill();
      child_.waitForFinished(1500);
    }
  }
  worker_.waitForFinished();
}

QStringList LocalAiViewModel::models() const
{
  QStringList result;
  for (const auto &m : LocalAi::catalog()) result << m.name();
  return result;
}

QStringList LocalAiViewModel::labels() const
{
  QStringList result;
  for (const auto &m : LocalAi::catalog())
    result << QStringLiteral("Qwen2.5-Coder %1  ·  %2").arg(m.tag.toUpper(),
        QLocale().formattedDataSize(m.bytes(), 2, QLocale::DataSizeSIFormat));
  return result;
}

void LocalAiViewModel::setEndpoint(const QString &endpoint)
{
  if (endpoint == endpoint_) return;
  endpoint_ = endpoint;
  emit endpointChanged();
}

QString LocalAiViewModel::status() const
{
  // The model can stay loaded while the user changes the UI language.
  switch (state_) {
    case State::Inactive: return {};
    case State::Checking: return tr("正在检测本地模型…");
    case State::Missing: return tr("尚未下载此模型");
    case State::Partial: return tr("下载尚未完成，可继续下载");
    case State::Shared: return tr("正在使用已有的 Ollama 模型");
    case State::Local: return tr("本地模型已就绪");
    case State::TimedOut: return tr("本地推理服务未就绪，请重新检测");
    case State::Exited: return tr("本地推理服务已退出，请重新检测");
    case State::Cancelled: return tr("操作已取消");
    case State::StorageError: return tr("无法创建本地模型目录");
    case State::Locked: return tr("本地模型目录正在使用或不可写");
    case State::CadFailed: return tr("建模引擎未通过沙箱自检，请重新检测");
    case State::CadInstalled: return tr("建模引擎安装完成");
    case State::Error: return error_;
  }
  return {};
}

void LocalAiViewModel::settle(State state, const QString &endpoint)
{
  checking_ = false;
  state_ = state;
  setEndpoint(endpoint);
  emit changed();
}

void LocalAiViewModel::invalidate()
{
  ++epoch_;
  probeTimedOut_ = false;
  checking_ = false;
  if (probe_) {
    auto *old = probe_.data();
    probe_.clear();
    old->disconnect(this);
    old->abort();
    old->deleteLater();
  }
  setEndpoint({});
}

void LocalAiViewModel::stopChild()
{
  if (stopping_) return;
  stopping_ = true;
  const auto token = ++stopToken_;
  if (child_.state() == QProcess::Running) child_.terminate();
  QTimer::singleShot(3000, this, [this, token] {
    if (stopping_ && stopToken_ == token) child_.kill();
  });
}

void LocalAiViewModel::select(const QString &name)
{
  auto next = LocalAi::find(name);
  if (model_.tag == next.tag) return;
  model_ = next;
  verifyingInstall_ = None;
  invalidate();
  owned_ = false;
  if (engineDone_) {
    if (operation_ != None) cancel();
    finishEngine(tr("操作已取消"));
  }
  if (operation_ != None) {
    resetPending_ = true;
    cancel();
    return;
  }
  inspect();
}

void LocalAiViewModel::refresh()
{
  if (!model_.valid() || busy()) return;
  invalidate();
  inspect();
}

void LocalAiViewModel::inspect()
{
  if (child_.state() != QProcess::NotRunning) { stopChild(); emit changed(); return; }
  lock_.reset();
  if (!model_.valid()) { settle(State::Inactive); return; }
  checking_ = true;
  owned_ = QDir(LocalAi::modelPath(root_, model_)).exists();
  state_ = State::Checking;
  emit changed();
  checkCad();
  if (LocalAi::installed(root_, model_) && !LocalAi::executable(root_).isEmpty()) launch();
  else probe(sharedPort_, true);
}

bool LocalAiViewModel::lock()
{
  if (lock_) return true;
  const auto dir = QDir(root_);
  if (!dir.mkpath(".")) { settle(State::StorageError); return false; }
  auto guard = std::make_unique<QLockFile>(dir.filePath("store.lock"));
  guard->setStaleLockTime(0);
  if (!guard->tryLock()) {
    settle(State::Locked); return false;
  }
  lock_ = std::move(guard);
  return true;
}

void LocalAiViewModel::launch()
{
  if (!lock()) return;
  QTcpServer portPicker;
  if (!portPicker.listen(QHostAddress::LocalHost, 0)) {
    lock_.reset();
    error_ = portPicker.errorString();
    settle(State::Error); return;
  }
  const quint16 port = portPicker.serverPort();
  portPicker.close();
  QProcessEnvironment env;
  for (const auto &key : {"PATH","TMPDIR","TMP","TEMP","SystemRoot","WINDIR","LOCALAPPDATA"})
    if (qEnvironmentVariableIsSet(key)) env.insert(key, qEnvironmentVariable(key));
  env.insert("HOME", root_);
  env.insert("USERPROFILE", root_);
  env.insert("OLLAMA_HOST", QStringLiteral("127.0.0.1:%1").arg(port));
  env.insert("OLLAMA_MODELS", LocalAi::modelPath(root_, model_));
  env.insert("OLLAMA_NO_CLOUD", "1");
  env.insert("OLLAMA_NUM_PARALLEL", "1");
  env.insert("OLLAMA_CONTEXT_LENGTH", "8192");
  child_.setProcessEnvironment(env);
  child_.setWorkingDirectory(root_);
  child_.setStandardOutputFile(QProcess::nullDevice());
  child_.setStandardErrorFile(QProcess::nullDevice());
  child_.start(LocalAi::executable(root_), {"serve"});
  probe(port, false);
}

void LocalAiViewModel::probe(quint16 port, bool shared, int tries)
{
  const auto token = epoch_;
  const auto base = QStringLiteral("http://127.0.0.1:%1").arg(port);
  QNetworkRequest request(QUrl(base + "/api/tags"));
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
  request.setTransferTimeout(shared ? 2000 : 1000);
  auto *reply = network_.get(request);
  probe_ = reply;
  connect(reply, &QNetworkReply::finished, this, [this, reply, token, base, shared, port, tries] {
    reply->deleteLater();
    if (token != epoch_ || reply != probe_) return;
    probe_.clear();
    if (reply->error() == QNetworkReply::NoError
        && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) {
      const auto rows = QJsonDocument::fromJson(reply->readAll()).object()["models"].toArray();
      for (const auto &row : rows) {
        const auto m = row.toObject();
        if (m["name"].toString() == model_.name() && m["digest"].toString() == model_.digest()
            && m["remote_host"].toString().isEmpty() && m["remote_model"].toString().isEmpty()) {
          settle(shared ? State::Shared : State::Local, base);
          return;
        }
      }
    }
    if (shared) {
      settle(owned_ ? State::Partial : State::Missing);
    } else if (tries < 35) {
      QTimer::singleShot(220, this, [this, token, port, tries] {
        if (token == epoch_ && checking_) probe(port, false, tries + 1);
      });
    } else {
      probeTimedOut_ = true;
      stopChild();
    }
  });
}

void LocalAiViewModel::checkCad()
{
  if (checkingCad_) return;
  checkingCad_ = true;
  const auto python = CadSandbox::resolvePythonExecutable({});
  cadProbe_.setFuture(QtConcurrent::run([runner = runner_, python] {
    if (!CadSandbox::checkBuild123dEnvironment(runner, python, false, nullptr)) return false;
    // Some system Python launchers import build123d but cannot start in Seatbelt.
    QTemporaryDir scratch;
    if (!scratch.isValid()) return false;
    const auto result = CadSandbox::runSandboxProcess("build123d", python, runner, {}, scratch.path(),
        QStringLiteral("from build123d import *\nPARAMS = {'width': 2.0}\nRESULT = Box(PARAMS['width'], 2, 2)"),
        QStringLiteral("Probe"), {}, 0.1, 0.5, false, 20000, 100, 100, 100);
    if (!result.ok) qDebug() << "CAD readiness:" << result.error.left(512);
    return result.ok && result.geometry.brepValid;
  }));
  emit cadChanged();
}

bool LocalAiViewModel::engineInstallSupported() const
{
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
  return true;
#else
  return false;
#endif
}

void LocalAiViewModel::checkThree()
{
  if (checkingThree_) return;
  checkingThree_ = true;
  const auto runner = CadSandbox::resolveRelativeCadAsset({}, nullptr, "scripts/cad/run_threejs_sandbox.mjs");
  const auto node = CadSandbox::resolveNodeExecutable({});
  const auto modules = CadSandbox::resolveThreejsNodeModulesDir();
  threeProbe_.setFuture(QtConcurrent::run([runner,node,modules] {
    return CadSandbox::checkThreejsEnvironment(runner, node, modules, true, nullptr);
  }));
}

void LocalAiViewModel::ensureEngine(const QString &engine, Ready done)
{
  if (!engineInstallSupported()) { done({}); return; }
  if (engineDone_ || busy() || checkingThree_) {
    done(tr("本地组件正在使用，请稍后重试"));
    return;
  }
  engineDone_ = std::move(done);
  requestedEngine_ = engine;
  if (engine == "build123d") {
    if (cadReady_) finishEngine({});
    else checkCad();
  } else if (engine == "threejs") {
    checkThree();
  } else if (engine == "triposr") {
    if (reconstructionAvailable()) finishEngine({});
    else offerEngine(engine);
  } else finishEngine(tr("未知的本地组件"));
}

void LocalAiViewModel::offerEngine(const QString &engine)
{
  pendingEngine_ = engine;
  emit engineChanged();
}

void LocalAiViewModel::answerEngine(bool install)
{
  if (pendingEngine_.isEmpty()) return;
  if (!install) {
    if (installingEngine_) cancel();
    else finishEngine(tr("操作已取消"));
    return;
  }
  if (installingEngine_) return;
  if (busy() || !lock()) { finishEngine(status()); return; }
  installingEngine_ = true;
  run(pendingEngine_ == "threejs" ? Three : pendingEngine_ == "triposr" ? Reconstruction : Cad);
  emit engineChanged();
}

void LocalAiViewModel::finishEngine(const QString &error)
{
  auto done = std::exchange(engineDone_, {});
  requestedEngine_.clear();
  pendingEngine_.clear();
  installingEngine_ = false;
  emit engineChanged();
  if (done) done(error);
}

bool LocalAiViewModel::canInstallCad() const
{
#ifdef Q_OS_MACOS
  return true;
#else
  return false;
#endif
}

void LocalAiViewModel::run(Operation op)
{
  if (!lock()) return;
  operation_ = op;
  if (op == Remove) worker_.setFuture(QtConcurrent::run(&LocalAi::remove, root_, model_));
  else if (op == Three) worker_.setFuture(QtConcurrent::run(&LocalAi::installThree, root_));
  else if (op == Reconstruction) worker_.setFuture(QtConcurrent::run(&LocalAi::installReconstruction, root_, reconstructionScripts()));
  else if (op == Cad) worker_.setFuture(QtConcurrent::run(installCadJob_, root_));
  else {
    LocalAi::Paths paths{root_};
    paths.ollama = LocalAi::executable(root_);
    worker_.setFuture(QtConcurrent::run(&LocalAi::install, paths, model_));
  }
  emit changed();
  emit progressChanged();
}
void LocalAiViewModel::download()
{
  if (canDownload()) run(Install);
}
void LocalAiViewModel::installCad()
{
  if (!engineDone_ && model_.valid() && canInstallCad() && !checkingCad() && !cadReady_ && !busy()) run(Cad);
}
void LocalAiViewModel::cancel()
{
  if (verifyingInstall_ != None) {
    // A probe can finish later and update availability, but the waiting AI
    // command must never resume after the user has cancelled it.
    verifyingInstall_ = None;
    state_ = State::Cancelled;
    if (installingEngine_) finishEngine(status());
    emit changed();
  } else if (canCancel()) {
    cancelRequested_ = true;
    worker_.cancel();
  }
}
void LocalAiViewModel::removeModel()
{
  if (!canRemove() || !lock()) return;
  invalidate();
  if (child_.state() != QProcess::NotRunning) {
    operation_ = Remove;
    stopChild();
    emit changed();
  } else run(Remove);
}
void LocalAiViewModel::finished()
{
  const auto op = operation_;
  operation_ = None;
  if (child_.state() == QProcess::NotRunning) lock_.reset();
  const bool canceled = std::exchange(cancelRequested_, false) || worker_.isCanceled();
  if (std::exchange(resetPending_, false)) { inspect(); return; }
  if (model_.valid()) owned_ = QDir(LocalAi::modelPath(root_, model_)).exists();
  if (canceled || !worker_.result().isEmpty()) {
    if (canceled) state_ = State::Cancelled;
    else {
      state_ = State::Error;
      error_ = worker_.result();
    }
    if (installingEngine_) finishEngine(status());
    emit changed();
    return;
  }
  if (op == Three) {
    verifyingInstall_ = op;
    checkThree();
    emit changed();
    return;
  }
  if (op == Reconstruction) {
    emit reconstructionChanged();
    finishEngine(reconstructionAvailable() ? QString() : tr("请检查 TripoSR 安装路径"));
    emit changed();
    return;
  }
  if (op == Cad) {
    verifyingInstall_ = op;
    checkCad();
    emit changed();
  } else inspect();
}
} // namespace OWzx
