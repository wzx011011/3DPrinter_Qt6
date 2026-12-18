#include "core/services/CadSandboxRunner.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>

namespace OWzx {
namespace CadSandbox {

namespace {

QVector3D arrayToVec3(const QJsonArray &arr) {
  if (arr.size() < 3)
    return {};
  return QVector3D(float(arr.at(0).toDouble()), float(arr.at(1).toDouble()),
                   float(arr.at(2).toDouble()));
}

QVector3D objectToVec3(const QJsonObject &obj) {
  return QVector3D(float(obj.value(QStringLiteral("x")).toDouble()),
                   float(obj.value(QStringLiteral("y")).toDouble()),
                   float(obj.value(QStringLiteral("z")).toDouble()));
}

CadParamDescriptor parseParamDescriptor(const QJsonObject &obj) {
  CadParamDescriptor d;
  d.name = obj.value(QStringLiteral("name")).toString();
  d.type = obj.value(QStringLiteral("type")).toString(QStringLiteral("number"));
  d.value = obj.value(QStringLiteral("value")).toVariant();
  if (obj.contains(QStringLiteral("min")))
    d.minValue = obj.value(QStringLiteral("min")).toVariant();
  if (obj.contains(QStringLiteral("max")))
    d.maxValue = obj.value(QStringLiteral("max")).toVariant();
  if (obj.contains(QStringLiteral("step")))
    d.step = obj.value(QStringLiteral("step")).toVariant();
  d.unit = obj.value(QStringLiteral("unit")).toString();
  d.label = obj.value(QStringLiteral("label")).toString(d.name);
  d.inferredBounds = obj.value(QStringLiteral("inferredBounds")).toBool(false);
  return d;
}

CadGeometryCheck parseGeometryCheck(const QJsonObject &obj) {
  CadGeometryCheck g;
  if (obj.isEmpty())
    return g;
  g.valid = true;
  g.bboxMinMm = arrayToVec3(obj.value(QStringLiteral("bboxMinMm")).toArray());
  g.bboxMaxMm = arrayToVec3(obj.value(QStringLiteral("bboxMaxMm")).toArray());
  g.sizeMm = objectToVec3(obj.value(QStringLiteral("sizeMm")).toObject());
  g.volumeMm3 = obj.value(QStringLiteral("volumeMm3")).toDouble();
  g.volumeCm3 = obj.value(QStringLiteral("volumeCm3")).toDouble(g.volumeMm3 / 1000.0);
  g.surfaceAreaMm2 = obj.value(QStringLiteral("surfaceAreaMm2")).toDouble();
  g.solidCount = obj.value(QStringLiteral("solidCount")).toInt();
  g.shellCount = obj.value(QStringLiteral("shellCount")).toInt();
  g.triangleCount = obj.value(QStringLiteral("triangleCount")).toInt();
  g.openEdges = obj.value(QStringLiteral("openEdges")).toInt();
  g.nonManifoldEdges = obj.value(QStringLiteral("nonManifoldEdges")).toInt();
  g.brepValid = obj.value(QStringLiteral("brepValid")).toBool();
  g.brepManifold = obj.value(QStringLiteral("brepManifold")).toBool();
  g.meshWatertight = obj.value(QStringLiteral("meshWatertight")).toBool();
  g.watertight = obj.value(QStringLiteral("watertight")).toBool();
  return g;
}

/// RAII guard removing the per-run scratch directory unless disarmed.
/// Guarantees deterministic cleanup on every failure path (environment
/// error, spawn failure, timeout, unparsable payload); success keeps the
/// directory because the reported .step/.stl artifacts live in it.
class RunDirGuard {
 public:
  explicit RunDirGuard(const QString &dir) : dir_(dir) {}
  RunDirGuard(const RunDirGuard &) = delete;
  RunDirGuard &operator=(const RunDirGuard &) = delete;
  ~RunDirGuard() {
    if (keep_ || dir_.isEmpty())
      return;
    QDir(dir_).removeRecursively();
  }
  void keep() { keep_ = true; }

 private:
  QString dir_;
  bool keep_ = false;
};

/// Ensures a timed-out child is fully reaped before the caller inspects
/// partial output: SIGKILL, then bounded waits; QProcess's destructor
/// performs the final blocking reap, so no zombie process can outlive a
/// failed run.
void reapKilledProcess(QProcess &proc) {
  if (proc.state() == QProcess::NotRunning)
    return;
  proc.kill();
  if (!proc.waitForFinished(3000)) {
    proc.kill();
    proc.waitForFinished(5000);
  }
}

}  // namespace

QString normalizeCadEngine(const QString &engine) {
  return engine.trimmed().compare(QStringLiteral("threejs"), Qt::CaseInsensitive) == 0
             ? QStringLiteral("threejs")
             : QStringLiteral("build123d");
}

QString resolveRelativeCadAsset(const QString &explicitPath,
                                const char *envVar,
                                const QString &relPath) {
  if (!explicitPath.isEmpty() && QFileInfo::exists(explicitPath))
    return explicitPath;

  if (envVar && *envVar) {
    const QString envVal = qEnvironmentVariable(envVar).trimmed();
    if (!envVal.isEmpty() && QFileInfo::exists(envVal))
      return envVal;
  }

  const QStringList roots = {
      QCoreApplication::applicationDirPath(),
      QDir::currentPath(),
  };
  for (const QString &start : roots) {
    if (start.isEmpty())
      continue;
    QDir dir(start);
    for (int depth = 0; depth < 7; ++depth) {
      const QString candidate = dir.filePath(relPath);
      if (QFileInfo::exists(candidate))
        return QDir::cleanPath(candidate);
      if (!dir.cdUp())
        break;
    }
  }

  const QString bundlePath = QDir::cleanPath(
      QCoreApplication::applicationDirPath() +
      QStringLiteral("/../Resources/") + relPath);
  if (QFileInfo::exists(bundlePath))
    return bundlePath;

#ifdef OWZX_CAD_SOURCE_DIR
  const QString srcPath = QDir(QStringLiteral(OWZX_CAD_SOURCE_DIR)).filePath(relPath);
  if (QFileInfo::exists(srcPath))
    return QDir::cleanPath(srcPath);
#endif

  return {};
}

bool hasThreejsPackages(const QString &nodeModulesDir) {
  if (nodeModulesDir.isEmpty())
    return false;
  const QDir dir(nodeModulesDir);
  return QFileInfo::exists(dir.filePath(QStringLiteral("three/build/three.module.js"))) &&
         QFileInfo::exists(dir.filePath(QStringLiteral("manifold-3d/manifold.js")));
}

QString resolvePythonExecutable(const QString &explicitPath) {
  if (!explicitPath.isEmpty() && QFileInfo::exists(explicitPath))
    return explicitPath;

  const QString envPy = qEnvironmentVariable("OWZX_CAD_PYTHON").trimmed();
  if (!envPy.isEmpty() && QFileInfo::exists(envPy))
    return envPy;

  const QString appDir = QCoreApplication::applicationDirPath();
  QStringList candidates = {
#ifdef Q_OS_WIN
      QDir::homePath() + QStringLiteral("/.cache/owzx-cad-venv/Scripts/python.exe"),
      qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/owzx-cad-venv/Scripts/python.exe"),
      appDir + QStringLiteral("/cad-venv/Scripts/python.exe"),
#else
      QDir::homePath() + QStringLiteral("/.cache/owzx-cad-venv/bin/python"),
      QDir::homePath() + QStringLiteral("/.cache/owzx-cad-venv/bin/python3"),
      QStringLiteral("/tmp/owzx-build123d-env/bin/python"),
      appDir + QStringLiteral("/cad-venv/bin/python"),
      appDir + QStringLiteral("/../Resources/cad-venv/bin/python"),
#endif
  };

  for (const QString &c : candidates) {
    if (!c.isEmpty() && QFileInfo::exists(c))
      return QDir::cleanPath(c);
  }

  const QString py3 = QStandardPaths::findExecutable(QStringLiteral("python3"));
  if (!py3.isEmpty())
    return py3;
  return QStandardPaths::findExecutable(QStringLiteral("python"));
}

QString resolveNodeExecutable(const QString &explicitPath) {
  if (!explicitPath.isEmpty() && QFileInfo::exists(explicitPath))
    return explicitPath;

  const QString envNode = qEnvironmentVariable("OWZX_CAD_NODE").trimmed();
  if (!envNode.isEmpty() && QFileInfo::exists(envNode))
    return envNode;

  const QString appDir = QCoreApplication::applicationDirPath();
  const QStringList candidates = {
#ifdef Q_OS_WIN
      appDir + QStringLiteral("/node.exe"),
      qEnvironmentVariable("ProgramFiles") + QStringLiteral("/nodejs/node.exe"),
      qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Programs/nodejs/node.exe"),
#else
      QStringLiteral("/opt/homebrew/bin/node"),
      QStringLiteral("/usr/local/bin/node"),
      appDir + QStringLiteral("/node"),
      appDir + QStringLiteral("/../Resources/node"),
#endif
  };
  for (const QString &c : candidates) {
    if (!c.isEmpty() && QFileInfo::exists(c))
      return QDir::cleanPath(c);
  }
  return QStandardPaths::findExecutable(QStringLiteral("node"));
}

QString resolveThreejsNodeModulesDir() {
  QStringList candidates;
  const QString envModules = qEnvironmentVariable("OWZX_THREEJS_NODE_MODULES").trimmed();
  if (!envModules.isEmpty()) {
    candidates << envModules << QDir(envModules).filePath(QStringLiteral("node_modules"));
  }
  const QString envSandboxDir = qEnvironmentVariable("OWZX_THREEJS_SANDBOX_DIR").trimmed();
  if (!envSandboxDir.isEmpty()) {
    candidates << QDir(envSandboxDir).filePath(QStringLiteral("node_modules"));
  }
  // Packaged app: the lean three + manifold-3d runtime ships next to the
  // runner script (EmberSlice.app/Contents/Resources/scripts/cad/node_modules)
  // and must win over the shared user cache so the bundle is self-contained.
  const QString runnerScript = resolveRelativeCadAsset(
      QString(), nullptr, QStringLiteral("scripts/cad/run_threejs_sandbox.mjs"));
  if (!runnerScript.isEmpty()) {
    candidates << QDir(QFileInfo(runnerScript).absolutePath())
                      .filePath(QStringLiteral("node_modules"));
  }
  const QString appDir = QCoreApplication::applicationDirPath();
  candidates << QDir::homePath() + QStringLiteral("/.cache/owzx-threejs-sandbox/node_modules")
#ifdef Q_OS_WIN
             << qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/owzx-threejs-sandbox/node_modules")
#endif
             << appDir + QStringLiteral("/threejs-sandbox/node_modules")
             << appDir + QStringLiteral("/../Resources/threejs-sandbox/node_modules")
             << QStringLiteral("/tmp/owzx-threejs-sandbox/node_modules");

  for (const QString &c : candidates) {
    const QString cleaned = QDir::cleanPath(c);
    if (hasThreejsPackages(cleaned))
      return cleaned;
  }
  return {};
}

bool checkBuild123dEnvironment(const QString &runnerScript,
                               const QString &pythonExe,
                               bool probeImport, QString *reason) {
  if (runnerScript.isEmpty() || !QFileInfo::exists(runnerScript)) {
    if (reason)
      *reason = QStringLiteral("Sandbox runner script not found (scripts/cad/run_build123d_sandbox.py)");
    return false;
  }
  if (pythonExe.isEmpty() || !QFileInfo::exists(pythonExe)) {
    if (reason)
      *reason = QStringLiteral("Python interpreter not found");
    return false;
  }
  if (probeImport) {
    QProcess probe;
    probe.setProgram(pythonExe);
    probe.setArguments({QStringLiteral("-c"), QStringLiteral("import build123d")});
    probe.start();
    if (!probe.waitForStarted(3000) || !probe.waitForFinished(10000) ||
        probe.exitCode() != 0) {
      if (reason) {
        const QString err = QString::fromUtf8(probe.readAllStandardError()).trimmed();
        *reason = err.isEmpty()
                      ? QStringLiteral("build123d package is not installed in %1").arg(pythonExe)
                      : QStringLiteral("build123d import failed in %1: %2").arg(pythonExe, err);
      }
      return false;
    }
  }
  return true;
}

bool checkThreejsEnvironment(const QString &runnerScript,
                             const QString &nodeExe,
                             const QString &nodeModulesDir,
                             bool probeModules, QString *reason) {
  if (runnerScript.isEmpty() || !QFileInfo::exists(runnerScript)) {
    if (reason)
      *reason = QStringLiteral("Three.js sandbox runner script not found (scripts/cad/run_threejs_sandbox.mjs)");
    return false;
  }
  if (nodeExe.isEmpty() || !QFileInfo::exists(nodeExe)) {
    if (reason)
      *reason = QStringLiteral("Node.js executable not found");
    return false;
  }
  if (nodeModulesDir.isEmpty()) {
    if (reason)
      *reason = QStringLiteral("three / manifold-3d packages not found in ~/.cache/owzx-threejs-sandbox");
    return false;
  }
  if (probeModules) {
    QProcess probe;
    probe.setProgram(nodeExe);
    probe.setArguments({
        QStringLiteral("--input-type=module"),
        QStringLiteral("-e"),
        QStringLiteral(
            "import path from 'node:path'; import { pathToFileURL } from 'node:url';"
            "const d = process.env.OWZX_THREEJS_NODE_MODULES;"
            "await import(pathToFileURL(path.join(d,'three/build/three.module.js')).href);"
            "const M = (await import(pathToFileURL(path.join(d,'manifold-3d/manifold.js')).href)).default;"
            "const w = await M(); w.setup();"),
    });
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("OWZX_THREEJS_NODE_MODULES"), nodeModulesDir);
    probe.setProcessEnvironment(env);
    probe.start();
    if (!probe.waitForStarted(3000) || !probe.waitForFinished(10000) ||
        probe.exitCode() != 0) {
      if (reason) {
        const QString err = QString::fromUtf8(probe.readAllStandardError()).trimmed();
        *reason = err.isEmpty()
                      ? QStringLiteral("three/manifold-3d probe failed in %1").arg(nodeExe)
                      : QStringLiteral("three/manifold-3d import failed in %1: %2").arg(nodeExe, err);
      }
      return false;
    }
  }
  return true;
}

QString probeBuild123dVersion(const QString &pythonExe) {
  if (pythonExe.isEmpty())
    return {};
  QProcess p;
  p.setProgram(pythonExe);
  p.setArguments({QStringLiteral("-c"),
                  QStringLiteral("import build123d; print(getattr(build123d, '__version__', 'installed'))")});
  p.start();
  if (p.waitForStarted(2000) && p.waitForFinished(5000) && p.exitCode() == 0)
    return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
  return {};
}

void evaluateBedFit(CadGeometryCheck &geo, double bedWidthMm,
                    double bedDepthMm, double bedHeightMm) {
  geo.bedWidthMm = bedWidthMm;
  geo.bedDepthMm = bedDepthMm;
  geo.bedHeightMm = bedHeightMm;
  geo.exceedsBedAxes.clear();
  if (!geo.valid) {
    geo.fitsBed = false;
    return;
  }
  constexpr double kEps = 0.01;
  if (bedWidthMm > 0.0 && double(geo.sizeMm.x()) > bedWidthMm + kEps)
    geo.exceedsBedAxes.append(QStringLiteral("x"));
  if (bedDepthMm > 0.0 && double(geo.sizeMm.y()) > bedDepthMm + kEps)
    geo.exceedsBedAxes.append(QStringLiteral("y"));
  if (bedHeightMm > 0.0 && double(geo.sizeMm.z()) > bedHeightMm + kEps)
    geo.exceedsBedAxes.append(QStringLiteral("z"));
  geo.fitsBed = geo.exceedsBedAxes.isEmpty();
}

CadBuildResult runSandboxProcess(const QString &engineRaw,
                                 const QString &runtimeExe,
                                 const QString &runnerScript,
                                 const QString &threejsNodeModules,
                                 const QString &outDir,
                                 const QString &script,
                                 const QString &modelName,
                                 const QVariantMap &paramOverrides,
                                 double stlTolerance,
                                 double stlAngularTolerance,
                                 bool checkOnly,
                                 int timeoutMs,
                                 double bedWidthMm,
                                 double bedDepthMm,
                                 double bedHeightMm) {
  const QString engine = normalizeCadEngine(engineRaw);
  const bool isThreejs = (engine == QLatin1String("threejs"));

  CadBuildResult res;
  res.engine = engine;
  res.name = modelName.trimmed().isEmpty() ? QStringLiteral("parametric_part")
                                           : modelName.trimmed();

  QElapsedTimer timer;
  timer.start();

  if (runnerScript.isEmpty() || !QFileInfo::exists(runnerScript)) {
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral("CAD sandbox runner script not found: %1").arg(runnerScript);
    res.stderrOutput = res.error;
    return res;
  }
  if (runtimeExe.isEmpty()) {
    res.errorType = QStringLiteral("environment_error");
    res.error = isThreejs
                    ? QStringLiteral(
                          "Node.js executable not found. Set OWZX_CAD_NODE or install "
                          "Node.js and run scripts/cad/setup_threejs_sandbox.sh.")
                    : QStringLiteral(
                          "Python interpreter with build123d not found. Set OWZX_CAD_PYTHON or "
                          "install build123d into ~/.cache/owzx-cad-venv.");
    res.stderrOutput = res.error;
    return res;
  }
  if (isThreejs && threejsNodeModules.isEmpty()) {
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral(
        "Three.js / manifold-3d packages not found. Run scripts/cad/setup_threejs_sandbox.sh "
        "or set OWZX_THREEJS_NODE_MODULES.");
    res.stderrOutput = res.error;
    return res;
  }
  if (outDir.isEmpty() || !QDir().mkpath(outDir)) {
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral("Failed to create CAD sandbox output directory");
    res.stderrOutput = res.error;
    return res;
  }

  // From here on every failure path deterministically removes the scratch
  // directory; only a successful build keeps it (.step/.stl live inside).
  RunDirGuard outDirGuard(outDir);

  const QString scriptFileName = isThreejs ? QStringLiteral("script.mjs")
                                           : QStringLiteral("script.py");
  const QString scriptPath = QDir(outDir).filePath(scriptFileName);
  {
    QFile sf(scriptPath);
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
      res.errorType = QStringLiteral("environment_error");
      res.error = QStringLiteral("Failed to write CAD script file: %1").arg(scriptPath);
      res.stderrOutput = res.error;
      return res;
    }
    sf.write(script.toUtf8());
    sf.close();
  }

  const QString resultJsonPath = QDir(outDir).filePath(QStringLiteral("cad_result.json"));

  // Use pure ASCII stem on disk so libslic3r/Windows std::string file open
  // paths never stumble over Unicode characters; display name stays UTF-8.
  QStringList args = {
      runnerScript,
      QStringLiteral("--script"),
      scriptPath,
      QStringLiteral("--out-dir"),
      outDir,
      QStringLiteral("--name"),
      QStringLiteral("part"),
      QStringLiteral("--stl-tolerance"),
      QString::number(stlTolerance, 'f', 6),
      QStringLiteral("--stl-angular-tolerance"),
      QString::number(stlAngularTolerance, 'f', 6),
      QStringLiteral("--result-json"),
      resultJsonPath,
  };
  if (isThreejs)
    args << QStringLiteral("--timeout-ms") << QString::number(timeoutMs);
  if (checkOnly)
    args << QStringLiteral("--check-only");

  if (!paramOverrides.isEmpty()) {
    const QString paramsPath = QDir(outDir).filePath(QStringLiteral("params.json"));
    QFile pf(paramsPath);
    if (!pf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      res.errorType = QStringLiteral("environment_error");
      res.error = QStringLiteral("Failed to write CAD parameter file");
      res.stderrOutput = res.error;
      return res;
    }
    pf.write(QJsonDocument(QJsonObject::fromVariantMap(paramOverrides))
                 .toJson(QJsonDocument::Compact));
    pf.close();
    args << QStringLiteral("--params-file") << paramsPath;
  }

  QProcess proc;
  proc.setProgram(runtimeExe);
  proc.setArguments(args);
  proc.setWorkingDirectory(outDir);
  proc.setProcessChannelMode(QProcess::SeparateChannels);

  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  if (isThreejs) {
    if (!threejsNodeModules.isEmpty())
      env.insert(QStringLiteral("OWZX_THREEJS_NODE_MODULES"), threejsNodeModules);
  } else {
    env.insert(QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1"));
    env.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
  }
  proc.setProcessEnvironment(env);

  proc.start();
  if (!proc.waitForStarted(5000)) {
    res.elapsedMs = int(timer.elapsed());
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral("Failed to start CAD %1 sandbox (%2): %3")
                    .arg(isThreejs ? QStringLiteral("Node.js") : QStringLiteral("Python"),
                         runtimeExe, proc.errorString());
    res.stderrOutput = res.error;
    return res;
  }

  if (!proc.waitForFinished(timeoutMs)) {
    reapKilledProcess(proc);
    res.elapsedMs = int(timer.elapsed());
    res.errorType = QStringLiteral("timeout");
    res.error = QStringLiteral("CAD script execution timed out after %1 ms")
                    .arg(timeoutMs);
    res.stderrOutput = QString::fromUtf8(proc.readAllStandardError());
    if (res.stderrOutput.isEmpty())
      res.stderrOutput = res.error;
    return res;
  }

  res.elapsedMs = int(timer.elapsed());
  const QByteArray rawStdout = proc.readAllStandardOutput();
  const QByteArray rawStderr = proc.readAllStandardError();

  QJsonObject payload;
  QFile rf(resultJsonPath);
  if (rf.open(QIODevice::ReadOnly)) {
    const QJsonDocument doc = QJsonDocument::fromJson(rf.readAll());
    if (doc.isObject())
      payload = doc.object();
    rf.close();
  }
  if (payload.isEmpty() && !rawStdout.trimmed().isEmpty()) {
    const QList<QByteArray> lines = rawStdout.trimmed().split('\n');
    for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
      const QJsonDocument doc = QJsonDocument::fromJson(it->trimmed());
      if (doc.isObject()) {
        payload = doc.object();
        break;
      }
    }
  }

  if (payload.isEmpty()) {
    res.ok = false;
    res.errorType = QStringLiteral("runtime_error");
    const QString errStr = QString::fromUtf8(rawStderr).trimmed();
    res.stderrOutput = errStr;
    res.stdoutOutput = QString::fromUtf8(rawStdout);
    res.error = errStr.isEmpty()
                    ? QStringLiteral("CAD sandbox exited with code %1 without output")
                          .arg(proc.exitCode())
                    : errStr.left(500);
    return res;
  }

  res.ok = payload.value(QStringLiteral("ok")).toBool(false);
  if (payload.contains(QStringLiteral("engine")))
    res.engine = normalizeCadEngine(payload.value(QStringLiteral("engine")).toString(engine));
  res.errorType = payload.value(QStringLiteral("errorType")).toString();
  res.error = payload.value(QStringLiteral("error")).toString();
  res.stderrOutput = payload.value(QStringLiteral("stderr")).toString();
  if (res.stderrOutput.isEmpty() && !rawStderr.isEmpty())
    res.stderrOutput = QString::fromUtf8(rawStderr).trimmed();
  res.stdoutOutput = payload.value(QStringLiteral("stdout")).toString();
  res.errorLine = payload.value(QStringLiteral("errorLine")).toInt(0);
  res.stepPath = payload.value(QStringLiteral("stepPath")).toString();
  res.stlPath = payload.value(QStringLiteral("stlPath")).toString();
  res.build123dVersion = payload.value(QStringLiteral("build123dVersion")).toString();
  res.engineVersion = payload.value(QStringLiteral("engineVersion")).toString();
  res.params = payload.value(QStringLiteral("params")).toObject().toVariantMap();

  const QJsonArray violations = payload.value(QStringLiteral("securityViolations")).toArray();
  for (const QJsonValue &v : violations)
    res.securityViolations.append(v.toString());

  const QJsonArray schemaArr = payload.value(QStringLiteral("paramSchema")).toArray();
  for (const QJsonValue &v : schemaArr) {
    if (v.isObject())
      res.paramSchema.append(parseParamDescriptor(v.toObject()));
  }

  const QJsonArray stepsArr = payload.value(QStringLiteral("buildSteps")).toArray();
  for (const QJsonValue &v : stepsArr) {
    if (!v.isObject())
      continue;
    const QJsonObject so = v.toObject();
    CadBuildStep step;
    step.index = so.value(QStringLiteral("index")).toInt(res.buildSteps.size());
    step.title = so.value(QStringLiteral("title")).toString();
    step.stlPath = so.value(QStringLiteral("stlPath")).toString();
    step.triangleCount = so.value(QStringLiteral("triangleCount")).toInt(0);
    step.volumeCm3 = so.value(QStringLiteral("volumeCm3")).toDouble(0.0);
    step.elapsedMs = so.value(QStringLiteral("elapsedMs")).toInt(0);
    if (!step.stlPath.isEmpty())
      res.buildSteps.append(step);
  }

  if (payload.contains(QStringLiteral("geometry"))) {
    res.geometry = parseGeometryCheck(payload.value(QStringLiteral("geometry")).toObject());
    evaluateBedFit(res.geometry, bedWidthMm, bedDepthMm, bedHeightMm);
  }

  if (!res.ok && res.error.isEmpty())
    res.error = res.stderrOutput.isEmpty() ? QStringLiteral("CAD execution failed") : res.stderrOutput.left(400);

  // Success: the scratch dir holds the .step/.stl artifacts referenced by
  // the result — keep it and hand cleanup responsibility to the caller's
  // work-root lifecycle.
  outDirGuard.keep();
  return res;
}

}  // namespace CadSandbox

}  // namespace OWzx
