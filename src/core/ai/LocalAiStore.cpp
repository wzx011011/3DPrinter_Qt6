#include "LocalAiStore.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QTimer>

namespace OWzx::LocalAi {
namespace {
constexpr auto kRuntime = "/ollama-0.40.25";
constexpr qint64 MiB = 1024 * 1024;
QByteArray sha(const QByteArray &bytes)
{
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}
QJsonArray files(const Model &model)
{
  const auto obj = QJsonDocument::fromJson(model.manifest).object();
  auto layers = obj["layers"].toArray();
  layers.append(obj["config"]);
  return layers;
}
QString blobName(const QJsonObject &layer)
{
  return QStringLiteral("/blobs/") + layer["digest"].toString().replace(':', '-');
}
QString manifestName(const Model &model)
{
  return QStringLiteral("/manifests/registry.ollama.ai/library/qwen2.5-coder/") + model.tag;
}
QString systemTool(const QString &name)
{
  QStringList dirs;
#ifdef Q_OS_MACOS
  dirs << QStringLiteral("/opt/homebrew/bin") << QStringLiteral("/usr/local/bin");
  if (name == "ollama") dirs << QStringLiteral("/Applications/Ollama.app/Contents/Resources");
#elif defined(Q_OS_WIN)
  dirs << QDir::homePath() + QStringLiteral("/AppData/Local/Programs/Ollama");
#endif
  dirs += QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
  const auto known = QStandardPaths::findExecutable(name, dirs);
  return known.isEmpty() ? QStandardPaths::findExecutable(name) : known;
}
} // namespace

// Frozen, unmodified Ollama registry manifests. Never resolve a mutable
// model tag to a new payload without reviewing the new digests and size.
const QList<Model> &catalog()
{
  static const QList<Model> models{
      {QStringLiteral("7b"), QByteArrayLiteral(R"ollama({"schemaVersion":2,"mediaType":"application/vnd.docker.distribution.manifest.v2+json","config":{"mediaType":"application/vnd.docker.container.image.v1+json","digest":"sha256:d9bb33f2786931fea42f50936a2424818aa2f14500638af2f01861eb2c8fb446","size":487},"layers":[{"mediaType":"application/vnd.ollama.image.model","digest":"sha256:60e05f2100071479f596b964f89f510f057ce397ea22f2833a0cfe029bfc2463","size":4683074048},{"mediaType":"application/vnd.ollama.image.system","digest":"sha256:66b9ea09bd5b7099cbb4fc820f31b575c0366fa439b08245566692c6784e281e","size":68},{"mediaType":"application/vnd.ollama.image.template","digest":"sha256:1e65450c30670713aa47fe23e8b9662bdf4065e81cc8e3cbfaa98924fcc0d320","size":1615},{"mediaType":"application/vnd.ollama.image.license","digest":"sha256:832dd9e00a68dd83b3c3fb9f5588dad7dcf337a0db50f7d9483f310cd292e92e","size":11343}]})ollama")},
      {QStringLiteral("1.5b"), QByteArrayLiteral(R"ollama({"schemaVersion":2,"mediaType":"application/vnd.docker.distribution.manifest.v2+json","config":{"mediaType":"application/vnd.docker.container.image.v1+json","digest":"sha256:152cb442202b836b5415fe4397169982b74dc3bdbb06b9777a126e0161c740da","size":487},"layers":[{"mediaType":"application/vnd.ollama.image.model","digest":"sha256:29d8c98fa6b098e200069bfb88b9508dc3e85586d20cba59f8dda9a808165104","size":986048576},{"mediaType":"application/vnd.ollama.image.system","digest":"sha256:66b9ea09bd5b7099cbb4fc820f31b575c0366fa439b08245566692c6784e281e","size":68},{"mediaType":"application/vnd.ollama.image.template","digest":"sha256:1e65450c30670713aa47fe23e8b9662bdf4065e81cc8e3cbfaa98924fcc0d320","size":1615},{"mediaType":"application/vnd.ollama.image.license","digest":"sha256:832dd9e00a68dd83b3c3fb9f5588dad7dcf337a0db50f7d9483f310cd292e92e","size":11343}]})ollama")},
  };
  return models;
}

Model find(const QString &name)
{
  for (const auto &model : catalog())
    if (model.name() == name) return model;
  return {};
}
QString Model::name() const { return QStringLiteral("qwen2.5-coder:") + tag; }
QString Model::digest() const { return QString::fromLatin1(sha(manifest)); }
qint64 Model::bytes() const
{
  qint64 result = 0;
  for (const auto &file : files(*this))
    result += file.toObject()["size"].toInteger();
  return result;
}
QString defaultRoot()
{
  return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
         + QStringLiteral("/local-ai");
}
QString managedPython(const QString &root)
{
  // Keep the venv entry point, but resolve storage aliases for the sandbox.
  const auto base = QDir(root).canonicalPath();
  return (base.isEmpty() ? root : base) + QStringLiteral("/cad/bin/python");
}
QString modelPath(const QString &root, const Model &model)
{
  return root + QStringLiteral("/models-") + model.tag;
}
bool installed(const QString &root, const Model &model)
{
  if (!model.valid()) return false;
  const auto path = modelPath(root, model);
  QFile manifest(path + manifestName(model));
  if (!manifest.open(QIODevice::ReadOnly) || manifest.size() != model.manifest.size()
      || manifest.readAll() != model.manifest) return false;
  for (const auto &file : files(model)) {
    const auto obj = file.toObject();
    if (QFileInfo(path + blobName(obj)).size() != obj["size"].toInteger()) return false;
  }
  return true;
}
QString executable(const QString &root)
{
  const auto managed = root + QLatin1String(kRuntime) + QStringLiteral("/ollama");
  if (QFileInfo(managed).isExecutable()) return managed;
  return systemTool(QStringLiteral("ollama"));
}

namespace {
class Transfer {
public:
  explicit Transfer(Job &job) : job(job) { job.setProgressRange(0, 1000); }
  Job &job;
  QNetworkAccessManager network;
  qint64 total = 0;
  qint64 completed = 0;
  QString error;
  QString pythonRoot;

  void report(const QString &text)
  {
    if (!job.isCanceled())
      job.setProgressValueAndText(int(qMin<qint64>(999, 1000 * completed / qMax<qint64>(1, total))), text);
  }

  // Persist a contiguous prefix only. A redirect, error page or mismatched
  // range must never be appended to a partially downloaded file.
  bool fetch(const QUrl &url, const QString &target, const QByteArray &digest, qint64 size,
             const QString &label, bool resumable = true)
  {
    const QString partial = target + QStringLiteral(".part");
    const auto directory = QFileInfo(target).absolutePath();
    if (!QDir().mkpath(directory)) { error = directory; return false; }
    const bool present = QFileInfo::exists(target);
    QFile file(present ? target : partial);
    if (!file.open(present ? QIODevice::ReadOnly : QIODevice::ReadWrite)) {
      error = file.errorString(); return false;
    }
    if (!present && !resumable && !file.resize(0)) { error = file.errorString(); return false; }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    report(QCoreApplication::translate("LocalAiStore", "正在校验文件…"));
    while (!file.atEnd()) {
      if (job.isCanceled()) return false;
      const auto block = file.read(MiB);
      if (block.isEmpty()) { error = file.errorString(); return false; }
      hash.addData(block);
      completed += block.size();
    }
    QStorageInfo disk(directory);
    if (disk.isValid() && disk.bytesAvailable() < size - file.pos() + 64 * MiB) {
      error = QCoreApplication::translate("LocalAiStore", "磁盘可用空间不足"); return false;
    }
    int failures = 0;
    while (!present && file.pos() < size && !job.isCanceled()) {
      const auto start = file.pos();
      const qint64 end = qMin(size, start + 32 * MiB) - 1;
      QNetworkRequest request(url);
      request.setRawHeader("Accept-Encoding", "identity");
      if (resumable) request.setRawHeader("Range", "bytes=" + QByteArray::number(start) + "-" + QByteArray::number(end));
      request.setTransferTimeout(45000);
      QEventLoop loop;
      QTimer cancellation;
      auto *reply = network.get(request);
      reply->setReadBufferSize(2 * MiB);
      QObject::connect(&cancellation, &QTimer::timeout, reply, [&] {
        if (job.isCanceled()) reply->abort();
      });
      const auto consume = [&] {
        if (job.isCanceled() || !error.isEmpty()) return;
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status != 206 && status != 200) { reply->readAll(); return; }
        const auto expected = "bytes " + QByteArray::number(start) + "-" + QByteArray::number(end)
                              + "/" + QByteArray::number(size);
        const auto length = reply->header(QNetworkRequest::ContentLengthHeader);
        if ((status == 206 && reply->rawHeader("Content-Range") != expected)
            || (status == 200 && (start || (length.isValid() && length.toLongLong() != size)))) {
          error = QCoreApplication::translate("LocalAiStore", "服务器返回的文件范围不正确"); reply->abort(); return;
        }
        while (reply->bytesAvailable() && !job.isCanceled()) {
          const auto block = reply->read(MiB);
          if (block.isEmpty()) break;
          if (file.pos() + block.size() > (status == 206 ? end + 1 : size)
              || file.write(block) != block.size()) {
            error = file.errorString(); reply->abort(); return;
          }
          hash.addData(block);
          completed += block.size();
          report(label);
        }
      };
      QObject::connect(reply, &QNetworkReply::readyRead, &loop, consume);
      QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
      cancellation.start(140);
      if (!reply->isFinished()) loop.exec();
      if (reply->isOpen()) consume();
      const auto detail = reply->errorString();
      delete reply;
      if (!error.isEmpty() || job.isCanceled()) return false;
      if (!resumable && file.pos() < size) {
        completed -= file.pos();
        if (!file.resize(0) || !file.seek(0)) { error = file.errorString(); return false; }
        hash.reset();
      }
      if (file.pos() != start) failures = 0;
      else if (++failures >= 3) { error = detail; return false; }
    }
    if (job.isCanceled()) return false;
    if (!present && !file.flush()) { error = file.errorString(); return false; }
    const auto received = file.size();
    file.close();
    if (received != size || hash.result().toHex() != digest) {
      file.remove();
      error = QCoreApplication::translate("LocalAiStore", "文件校验失败，请重新下载"); return false;
    }
    if (!present && !file.rename(target)) { error = file.errorString(); return false; }
    return true;
  }

  bool run(const QString &bin, const QStringList &args, int timeout = 120000)
  {
    if (job.isCanceled()) return false;
    QProcess process;
    if (!pythonRoot.isEmpty()) {
      auto env = QProcessEnvironment::systemEnvironment();
      env.insert("UV_PYTHON_INSTALL_DIR", pythonRoot + "/python");
      env.insert("UV_PYTHON_BIN_DIR", pythonRoot + "/pybin");
      env.insert("UV_NO_MODIFY_PATH", "1");
      env.insert("UV_NO_CACHE", "1");
      process.setProcessEnvironment(env);
    }
    process.setProgram(bin);
    process.setArguments(args);
    process.start();
    if (!process.waitForStarted()) { error = process.errorString(); return false; }
    QElapsedTimer clock;
    clock.start();
    while (process.state() != QProcess::NotRunning && !process.waitForFinished(200)) {
      if (job.isCanceled() || clock.elapsed() > timeout) {
        process.kill();
        process.waitForFinished();
        error = QCoreApplication::translate("LocalAiStore", "安装超时"); return false;
      }
    }
    if (process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0) return true;
    qWarning() << "Component installation failed" << QFileInfo(bin).fileName() << process.exitCode()
               << process.readAllStandardError().right(600);
    error = QCoreApplication::translate("LocalAiStore", "无法安装本地组件，请检查网络和可用空间");
    return false;
  }

#ifdef Q_OS_MACOS
  bool unpack(const QString &bin, const QString &dir)
  {
    QTemporaryDir stage(QFileInfo(dir).absolutePath() + QStringLiteral("/extract-XXXXXX"));
    if (!stage.isValid()) { error = stage.errorString(); return false; }
    if (!run(QStringLiteral("/usr/bin/tar"), {"-xzf", bin, "-C", stage.path()}))
      return false;
    if (!QDir().rename(stage.path(), dir)) { error = dir; return false; }
    stage.setAutoRemove(false);
    QFile::remove(bin);
    return true;
  }
#endif
};

QString installFiles(Transfer &t, const Paths &paths, const Model &model)
{
  t.total = model.bytes();
  if (paths.ollama.isEmpty()) {
#ifdef Q_OS_MACOS
    const auto archive = paths.root + QStringLiteral("/ollama-0.40.25.tgz");
    constexpr auto bytes = 195338844;
    t.total += bytes;
    if (!t.fetch(QUrl("https://github.com/ollama/ollama/releases/download/v0.40.25/ollama-darwin.tgz"),
                 archive, "156f23311c9c6fe4c103f9f8dcbb9333856993d670991ab77205cfe23eadd988",
                 bytes, QCoreApplication::translate("LocalAiStore", "正在下载 Ollama…"))
        || !t.unpack(archive, paths.root + QLatin1String(kRuntime))) return t.error;
#else
    return QCoreApplication::translate("LocalAiStore", "请先安装 Ollama");
#endif
  }
  const auto path = modelPath(paths.root, model);
  for (const auto &file : files(model)) {
    const auto entry = file.toObject();
    const auto digest = entry["digest"].toString();
    auto url = paths.registry;
    url.setPath("/v2/library/qwen2.5-coder/blobs/" + digest);
    if (!t.fetch(url, path + blobName(entry), digest.mid(7).toLatin1(),
                 entry["size"].toInteger(), QCoreApplication::translate("LocalAiStore", "正在下载模型…"))) return t.error;
  }
  if (t.job.isCanceled()) return {};
  const auto name = path + manifestName(model);
  QSaveFile manifest(name);
  if (!QDir().mkpath(QFileInfo(name).absolutePath()) || !manifest.open(QIODevice::WriteOnly)
      || manifest.write(model.manifest) != model.manifest.size() || !manifest.commit())
    return manifest.errorString();
  return {};
}
} // namespace

void install(Job &job, const Paths &paths, const Model &model)
{
  if (!find(model.name()).valid() || paths.root.isEmpty() || QFileInfo(modelPath(paths.root, model)).isSymLink()) { job.addResult(QCoreApplication::translate("LocalAiStore", "未知的本地模型")); return; }
  Transfer transfer(job);
  job.addResult(installFiles(transfer, paths, model));
}
QString managedNode(const QString &root)
{
  return root + QStringLiteral("/three/bin/node");
}

#ifdef Q_OS_MACOS
namespace {
QString prepareUv(Transfer &t, const QString &root)
{
  QString uv = systemTool("uv");
#if defined(Q_PROCESSOR_ARM_64)
  if (uv.isEmpty()) {
    const auto archive = root + QStringLiteral("/uv-0.13.8.tar.gz");
    const auto folder = root + QStringLiteral("/uv-0.13.8");
    uv = folder + QStringLiteral("/uv-aarch64-apple-darwin/uv");
    if (!QFileInfo(uv).isExecutable()) {
      t.total = 14375545;
      if (!t.fetch(QUrl("https://github.com/astral-sh/uv/releases/download/0.13.8/uv-aarch64-apple-darwin.tar.gz"),
                   archive, "6b71028a6b904f2ae3340ef52e595512de807d06c0a20eaef2f692581b246558",
                   t.total, QCoreApplication::translate("LocalAiStore", "正在下载 CAD 安装工具…")) || !t.unpack(archive, folder)) {
        return {};
      }
    }
  }
#endif
  if (uv.isEmpty()) t.error = QCoreApplication::translate("LocalAiStore", "请先安装 uv");
  t.pythonRoot = root;
  return uv;
}

void publish(Job &job, QTemporaryDir &temp, const QString &dest)
{
  if (job.isCanceled()) return;
  const auto old = temp.path() + QStringLiteral("-old");
  QDir dir;
  const bool backup = dir.exists(dest);
  if ((backup && !dir.rename(dest, old)) || !dir.rename(temp.path(), dest)) {
    if (backup && !dir.exists(dest)) dir.rename(old, dest);
    job.addResult(QCoreApplication::translate("LocalAiStore", "无法安装本地组件，请检查网络和可用空间"));
    return;
  }
  temp.setAutoRemove(false);
  if (backup) QDir(old).removeRecursively();
  job.addResult(QString());
}
}
#endif

void installCad(Job &job, const QString &root)
{
#ifdef Q_OS_MACOS
  if (root.isEmpty() || !QDir().mkpath(root)) {
    job.addResult(QCoreApplication::translate("LocalAiStore", "无法安装本地组件，请检查网络和可用空间"));
    return;
  }
  Transfer t(job);
  const auto uv = prepareUv(t, root);
  if (uv.isEmpty()) { job.addResult(t.error); return; }
  t.completed = 0;
  t.report(QCoreApplication::translate("LocalAiStore", "正在安装建模引擎…"));
  // Keep unfinished Python environments invisible to the CAD runner.
  t.pythonRoot = root;
  QTemporaryDir temp(root + "/cad-XXXXXX");
  const auto python = temp.path() + "/bin/python";
  if (!temp.isValid() ||
      !t.run(uv, {"--no-config", "venv", "--managed-python", "--python", "3.12", "--relocatable", temp.path()}, 300000)
      || !t.run(uv, {"--no-config", "pip", "install", "--python", python, "build123d==0.14.0"}, 600000)
      || !t.run(python, {"-I", "-c", "import build123d"})) {
    job.addResult(t.error.isEmpty() ? QCoreApplication::translate("LocalAiStore", "无法安装本地组件，请检查网络和可用空间") : t.error);
    return;
  }
  if (job.isCanceled()) return;
  const auto dest = root + QStringLiteral("/cad");
  publish(job, temp, dest);
#else
  Q_UNUSED(root);
  job.addResult(QCoreApplication::translate("LocalAiStore", "请先安装 build123d"));
#endif
}

void installThree(Job &job, const QString &root)
{
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
  const auto label = QCoreApplication::translate("LocalAiStore", "正在安装 Node.js、Three.js 和 Manifold3D…");
  Transfer t(job);
  t.total = 51058258 + 4795351 + 289090;
  if (root.isEmpty() || !QDir().mkpath(root)) { job.addResult("Invalid store"); return; }
  QTemporaryDir temp(root + "/three-XXXXXX");
  if (!temp.isValid()) { job.addResult(temp.errorString()); return; }
  const auto package = [&](const QString &url, const QString &subdir, qint64 size, const QByteArray &digest) {
    const auto archive = root + "/" + digest + ".tgz";
    const auto target = temp.path() + subdir;
    if (!t.fetch(QUrl(url), archive, digest, size, label) || !QDir().mkpath(target)
        || !t.run("/usr/bin/tar", {"-xzf", archive, "--strip-components", "1", "-C", target})) return false;
    QFile::remove(archive);
    return true;
  };
  if (!package("https://nodejs.org/dist/v24.14.0/node-v24.14.0-darwin-arm64.tar.gz", "", 51058258,
               "a1a54f46a750d2523d628d924aab61758a51c9dad3e0238beb14141be9615dd3")
      || !package("https://registry.npmjs.org/three/-/three-0.187.0.tgz", "/node_modules/three", 4795351,
                  "ff540832ded0cfe919764d24a3d88f3e2a05f23303f876423e4f893841e90728")
      || !package("https://registry.npmjs.org/manifold-3d/-/manifold-3d-4.0.0.tgz", "/node_modules/manifold-3d", 289090,
                  "156cb8f8e693d1b13bf3702618cd17ba0e3779133584d1160d4b3295ef4bfa65")
      || !t.run(temp.path()+"/bin/node", {"--input-type=module", "-e",
          "import {pathToFileURL} from 'node:url'; const base=pathToFileURL(process.argv[1]).href;"
          "const three=await import(base+'/three/build/three.module.js');"
          "const wasm=await (await import(base+'/manifold-3d/manifold.js')).default();wasm.setup();"
          "if(!three.BoxGeometry || wasm.Manifold.cube([1,1,1]).volume()!==1) process.exit(1);",
          temp.path()+"/node_modules"})) {
    job.addResult(t.error.isEmpty() ? label + " failed" : t.error);
    return;
  }
  publish(job, temp, root + "/three");
#else
  Q_UNUSED(root);
  job.addResult("Requires Apple Silicon");
#endif
}

void installReconstruction(Job &job, const QString &root, const QString &scripts)
{
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
  const auto label = QCoreApplication::translate("LocalAiStore", "正在安装 TripoSR 和模型权重…");
  const auto setup = scripts + "/setup_vibe_reconstruction.py";
  const auto lock = scripts + "/triposr-requirements.txt";
  if (root.isEmpty() || !QDir().mkpath(root) || !QFileInfo(setup).isFile() || !QFileInfo(lock).isFile()) {
    job.addResult("Missing TripoSR installer or store"); return;
  }
  Transfer t(job);
  const auto uv = prepareUv(t, root);
  if (uv.isEmpty()) { job.addResult(t.error); return; }
  QTemporaryDir temp(root + "/tripo-XXXXXX");
  if (!temp.isValid()) { job.addResult(temp.errorString()); return; }
  const auto bundle = root + "/tripo-download";
  const auto assets = bundle + "/tripo/";
  const auto venv = temp.path() + "/venv";
  const auto python = venv + "/bin/python";
  const auto runtime = temp.path() + "/runtime";
  t.completed = 0;
  t.total = 31239583 + 987 + 454 + 1677246742;
  if (!t.fetch(QUrl("https://codeload.github.com/VAST-AI-Research/TripoSR/tar.gz/refs/heads/main"),
               assets+"source.tar.gz", "2e601bcf7c8e0dd74c8f1d4f84a1d250a83f5a7f735ee8cfc947e8b6d48d5469", 31239583, label, false)
      || !t.fetch(QUrl("https://huggingface.co/stabilityai/TripoSR/resolve/main/config.yaml"),
                  assets+"config.yaml", "74ca708ce086bf68e97709ea6b3d91f14717921c04691e84043f0eb8fcc68e62", 987, label, false)
      || !t.fetch(QUrl("https://huggingface.co/facebook/dino-vitb16/resolve/main/config.json"),
                  assets+"dino.json", "b87c0270b97db085fd82cf114a761fd0f62ae7914fbd407c752a2260646b689c", 454, label, false)
      || !t.fetch(QUrl("https://huggingface.co/stabilityai/TripoSR/resolve/main/model.ckpt"),
                  assets+"model.ckpt", "429e2c6b22a0923967459de24d67f05962b235f79cde6b032aa7ed2ffcd970ee", 1677246742, label)
      || !t.run(uv, {"--no-config", "venv", "--managed-python", "--python", "3.12", "--relocatable", venv}, 300000)
      || !t.run(uv, {"--no-config", "pip", "install", "--python", python, "--target", temp.path()+"/ai",
                     "--only-binary", ":all:", "--require-hashes", "-r", lock}, 900000)
      || !t.run(python, {"-ESB", setup, bundle, "--ai-dir", temp.path()+"/ai", "--destination", runtime})
      || !t.run(python, {"-ISB", "-c", "import sys; sys.path.extend(sys.argv[1:]); import torch, trimesh, skimage; from tsr.system import TSR",
                         runtime+"/ai", runtime+"/TripoSR-main"})) {
    job.addResult(t.error); return;
  }
  QDir(temp.path()+"/ai").removeRecursively();
  if (job.isCanceled()) return;
  QDir(bundle).removeRecursively();
  publish(job, temp, root + "/triposr");
#else
  Q_UNUSED(root); Q_UNUSED(scripts);
  job.addResult("Requires Apple Silicon");
#endif
}

void remove(Job &job, const QString &root, const Model &model)
{
  if (!find(model.name()).valid() || root.isEmpty()) { job.addResult(QCoreApplication::translate("LocalAiStore", "未知的本地模型")); return; }
  const auto path = modelPath(root, model);
  job.addResult(!QFileInfo(path).isSymLink() && QDir(path).removeRecursively() ? QString() : QCoreApplication::translate("LocalAiStore", "无法移除本地文件"));
}

} // namespace OWzx::LocalAi
