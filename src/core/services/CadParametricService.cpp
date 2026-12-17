#include "core/services/CadParametricService.h"

#include "core/services/ProjectService.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

namespace OWzx {

namespace {

QJsonObject vec3ToJson(const QVector3D &v) {
  QJsonObject o;
  o.insert(QStringLiteral("x"), double(v.x()));
  o.insert(QStringLiteral("y"), double(v.y()));
  o.insert(QStringLiteral("z"), double(v.z()));
  return o;
}

QJsonArray vec3ToArray(const QVector3D &v) {
  return QJsonArray{double(v.x()), double(v.y()), double(v.z())};
}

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

CadBuildResult runSandboxProcess(const QString &pythonExe,
                                 const QString &runnerScript,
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
  CadBuildResult res;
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
  if (pythonExe.isEmpty()) {
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral(
        "Python interpreter with build123d not found. Set OWZX_CAD_PYTHON or "
        "install build123d into ~/.cache/owzx-cad-venv.");
    res.stderrOutput = res.error;
    return res;
  }
  if (outDir.isEmpty() || !QDir().mkpath(outDir)) {
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral("Failed to create CAD sandbox output directory");
    res.stderrOutput = res.error;
    return res;
  }

  const QString scriptPath = QDir(outDir).filePath(QStringLiteral("script.py"));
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
  proc.setProgram(pythonExe);
  proc.setArguments(args);
  proc.setWorkingDirectory(outDir);
  proc.setProcessChannelMode(QProcess::SeparateChannels);

  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1"));
  env.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
  proc.setProcessEnvironment(env);

  proc.start();
  if (!proc.waitForStarted(5000)) {
    res.elapsedMs = int(timer.elapsed());
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral("Failed to start CAD Python sandbox (%1): %2")
                    .arg(pythonExe, proc.errorString());
    res.stderrOutput = res.error;
    return res;
  }

  if (!proc.waitForFinished(timeoutMs)) {
    proc.kill();
    proc.waitForFinished(3000);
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
  res.params = payload.value(QStringLiteral("params")).toObject().toVariantMap();

  const QJsonArray violations = payload.value(QStringLiteral("securityViolations")).toArray();
  for (const QJsonValue &v : violations)
    res.securityViolations.append(v.toString());

  const QJsonArray schemaArr = payload.value(QStringLiteral("paramSchema")).toArray();
  for (const QJsonValue &v : schemaArr) {
    if (v.isObject())
      res.paramSchema.append(parseParamDescriptor(v.toObject()));
  }

  if (payload.contains(QStringLiteral("geometry"))) {
    res.geometry = parseGeometryCheck(payload.value(QStringLiteral("geometry")).toObject());
    CadParametricService::evaluateBedFit(res.geometry, bedWidthMm, bedDepthMm, bedHeightMm);
  }

  if (!res.ok && res.error.isEmpty())
    res.error = res.stderrOutput.isEmpty() ? QStringLiteral("CAD execution failed") : res.stderrOutput.left(400);

  return res;
}

}  // namespace

// ── Serialization helpers ────────────────────────────────────────────────────

QJsonObject CadRenderedView::toMetadataJson() const {
  QJsonObject o;
  o.insert(QStringLiteral("viewName"), viewName);
  o.insert(QStringLiteral("label"), label);
  o.insert(QStringLiteral("width"), width);
  o.insert(QStringLiteral("height"), height);
  o.insert(QStringLiteral("hasImage"), !pngBytes.isEmpty() || !base64Png.isEmpty());
  return o;
}

QJsonObject CadQuadViewSnapshot::toMetadataJson() const {
  QJsonObject o;
  o.insert(QStringLiteral("available"), available);
  o.insert(QStringLiteral("objectIndex"), objectIndex);
  o.insert(QStringLiteral("stableId"), QString::number(stableId));
  o.insert(QStringLiteral("expectedViews"),
           QJsonArray{QStringLiteral("isometric"), QStringLiteral("front"),
                      QStringLiteral("top"), QStringLiteral("right")});
  QJsonArray viewArr;
  for (const CadRenderedView &v : views)
    viewArr.append(v.toMetadataJson());
  o.insert(QStringLiteral("views"), viewArr);
  if (!unavailableReason.isEmpty())
    o.insert(QStringLiteral("unavailableReason"), unavailableReason);
  return o;
}

QJsonArray CadQuadViewSnapshot::toAnthropicImageBlocks() const {
  QJsonArray out;
  for (const CadRenderedView &v : views) {
    const QString b64 = !v.base64Png.isEmpty()
                            ? v.base64Png
                            : QString::fromLatin1(v.pngBytes.toBase64());
    if (b64.isEmpty())
      continue;
    QJsonObject src;
    src.insert(QStringLiteral("type"), QStringLiteral("base64"));
    src.insert(QStringLiteral("media_type"), QStringLiteral("image/png"));
    src.insert(QStringLiteral("data"), b64);
    QJsonObject img;
    img.insert(QStringLiteral("type"), QStringLiteral("image"));
    img.insert(QStringLiteral("source"), src);
    out.append(img);
  }
  return out;
}

QJsonArray CadQuadViewSnapshot::toOpenAiImageBlocks() const {
  QJsonArray out;
  for (const CadRenderedView &v : views) {
    const QString b64 = !v.base64Png.isEmpty()
                            ? v.base64Png
                            : QString::fromLatin1(v.pngBytes.toBase64());
    if (b64.isEmpty())
      continue;
    QJsonObject urlObj;
    urlObj.insert(QStringLiteral("url"),
                  QStringLiteral("data:image/png;base64,") + b64);
    QJsonObject img;
    img.insert(QStringLiteral("type"), QStringLiteral("image_url"));
    img.insert(QStringLiteral("image_url"), urlObj);
    out.append(img);
  }
  return out;
}

QJsonObject CadParamDescriptor::toJson() const {
  QJsonObject o;
  o.insert(QStringLiteral("name"), name);
  o.insert(QStringLiteral("type"), type);
  o.insert(QStringLiteral("value"), QJsonValue::fromVariant(value));
  if (minValue.isValid())
    o.insert(QStringLiteral("min"), QJsonValue::fromVariant(minValue));
  if (maxValue.isValid())
    o.insert(QStringLiteral("max"), QJsonValue::fromVariant(maxValue));
  if (step.isValid())
    o.insert(QStringLiteral("step"), QJsonValue::fromVariant(step));
  if (!unit.isEmpty())
    o.insert(QStringLiteral("unit"), unit);
  o.insert(QStringLiteral("label"), label.isEmpty() ? name : label);
  o.insert(QStringLiteral("inferredBounds"), inferredBounds);
  return o;
}

QVariantMap CadParamDescriptor::toVariantMap() const {
  return toJson().toVariantMap();
}

QJsonObject CadGeometryCheck::toJson() const {
  QJsonObject o;
  o.insert(QStringLiteral("valid"), valid);
  o.insert(QStringLiteral("bboxMinMm"), vec3ToArray(bboxMinMm));
  o.insert(QStringLiteral("bboxMaxMm"), vec3ToArray(bboxMaxMm));
  o.insert(QStringLiteral("sizeMm"), vec3ToJson(sizeMm));
  o.insert(QStringLiteral("volumeMm3"), volumeMm3);
  o.insert(QStringLiteral("volumeCm3"), volumeCm3);
  o.insert(QStringLiteral("surfaceAreaMm2"), surfaceAreaMm2);
  o.insert(QStringLiteral("solidCount"), solidCount);
  o.insert(QStringLiteral("shellCount"), shellCount);
  o.insert(QStringLiteral("triangleCount"), triangleCount);
  o.insert(QStringLiteral("openEdges"), openEdges);
  o.insert(QStringLiteral("nonManifoldEdges"), nonManifoldEdges);
  o.insert(QStringLiteral("brepValid"), brepValid);
  o.insert(QStringLiteral("brepManifold"), brepManifold);
  o.insert(QStringLiteral("meshWatertight"), meshWatertight);
  o.insert(QStringLiteral("watertight"), watertight);
  o.insert(QStringLiteral("fitsBed"), fitsBed);
  o.insert(QStringLiteral("exceedsBedAxes"), QJsonArray::fromStringList(exceedsBedAxes));
  o.insert(QStringLiteral("bedMm"),
           QJsonObject{{QStringLiteral("width"), bedWidthMm},
                       {QStringLiteral("depth"), bedDepthMm},
                       {QStringLiteral("height"), bedHeightMm}});
  return o;
}

QVariantMap CadGeometryCheck::toVariantMap() const {
  return toJson().toVariantMap();
}

QJsonObject CadBuildResult::toJson() const {
  QJsonObject o;
  o.insert(QStringLiteral("ok"), ok);
  if (!cadId.isEmpty())
    o.insert(QStringLiteral("cadId"), cadId);
  if (!name.isEmpty())
    o.insert(QStringLiteral("name"), name);
  if (!errorType.isEmpty())
    o.insert(QStringLiteral("errorType"), errorType);
  if (!error.isEmpty())
    o.insert(QStringLiteral("error"), error);
  if (!stderrOutput.isEmpty())
    o.insert(QStringLiteral("stderr"), stderrOutput);
  if (!stdoutOutput.isEmpty())
    o.insert(QStringLiteral("stdout"), stdoutOutput);
  if (errorLine > 0)
    o.insert(QStringLiteral("errorLine"), errorLine);
  if (!securityViolations.isEmpty())
    o.insert(QStringLiteral("securityViolations"),
             QJsonArray::fromStringList(securityViolations));
  if (!stepPath.isEmpty())
    o.insert(QStringLiteral("stepPath"), stepPath);
  if (!stlPath.isEmpty())
    o.insert(QStringLiteral("stlPath"), stlPath);
  if (!build123dVersion.isEmpty())
    o.insert(QStringLiteral("build123dVersion"), build123dVersion);
  o.insert(QStringLiteral("params"), QJsonObject::fromVariantMap(params));
  QJsonArray schemaArr;
  for (const CadParamDescriptor &p : paramSchema)
    schemaArr.append(p.toJson());
  o.insert(QStringLiteral("paramSchema"), schemaArr);
  if (geometry.valid)
    o.insert(QStringLiteral("geometry"), geometry.toJson());
  o.insert(QStringLiteral("elapsedMs"), elapsedMs);
  return o;
}

QJsonObject CadParametricRecord::toJson(int resolvedObjectIndex) const {
  QJsonObject o;
  o.insert(QStringLiteral("cadId"), cadId);
  o.insert(QStringLiteral("stableId"), QString::number(stableId));
  o.insert(QStringLiteral("objectIndex"),
           resolvedObjectIndex >= 0 ? resolvedObjectIndex : lastObjectIndex);
  o.insert(QStringLiteral("name"), name);
  o.insert(QStringLiteral("revision"), revision);
  o.insert(QStringLiteral("stepPath"), stepPath);
  o.insert(QStringLiteral("stlPath"), stlPath);
  o.insert(QStringLiteral("script"), script);
  o.insert(QStringLiteral("params"), QJsonObject::fromVariantMap(params));
  QJsonArray schemaArr;
  for (const CadParamDescriptor &p : paramSchema)
    schemaArr.append(p.toJson());
  o.insert(QStringLiteral("paramSchema"), schemaArr);
  o.insert(QStringLiteral("geometry"), geometry.toJson());
  return o;
}

QVariantMap CadParametricRecord::toVariantMap(int resolvedObjectIndex) const {
  return toJson(resolvedObjectIndex).toVariantMap();
}

// ── CadParametricService ─────────────────────────────────────────────────────

CadParametricService::CadParametricService(ProjectService *project,
                                           QObject *parent)
    : QObject(parent), project_(project) {
  qRegisterMetaType<OWzx::CadBuildResult>("OWzx::CadBuildResult");
  qRegisterMetaType<OWzx::CadQuadViewSnapshot>("OWzx::CadQuadViewSnapshot");
  workRootDir_ = std::make_unique<QTemporaryDir>(
      QDir::temp().filePath(QStringLiteral("owzx_cad_XXXXXX")));
}

CadParametricService::~CadParametricService() {
  cancelAsyncUpdate();
  workRootDir_.reset();
}

void CadParametricService::setPythonExecutable(const QString &pythonPath) {
  pythonExecutable_ = pythonPath.trimmed();
}

QString CadParametricService::resolvePythonExecutable() const {
  if (!pythonExecutable_.isEmpty() && QFileInfo::exists(pythonExecutable_))
    return pythonExecutable_;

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

void CadParametricService::setRunnerScriptPath(const QString &scriptPath) {
  runnerScriptPath_ = scriptPath.trimmed();
}

QString CadParametricService::resolveRunnerScriptPath() const {
  if (!runnerScriptPath_.isEmpty() && QFileInfo::exists(runnerScriptPath_))
    return runnerScriptPath_;

  const QString envRunner = qEnvironmentVariable("OWZX_CAD_RUNNER_SCRIPT").trimmed();
  if (!envRunner.isEmpty() && QFileInfo::exists(envRunner))
    return envRunner;

  const QString relScript = QStringLiteral("scripts/cad/run_build123d_sandbox.py");
  const QStringList roots = {
      QCoreApplication::applicationDirPath(),
      QDir::currentPath(),
  };
  for (const QString &start : roots) {
    if (start.isEmpty())
      continue;
    QDir dir(start);
    for (int depth = 0; depth < 7; ++depth) {
      const QString candidate = dir.filePath(relScript);
      if (QFileInfo::exists(candidate))
        return QDir::cleanPath(candidate);
      if (!dir.cdUp())
        break;
    }
  }

  const QString bundleScript = QDir::cleanPath(
      QCoreApplication::applicationDirPath() +
      QStringLiteral("/../Resources/") + relScript);
  if (QFileInfo::exists(bundleScript))
    return bundleScript;

#ifdef OWZX_CAD_SOURCE_DIR
  const QString srcScript = QDir(QStringLiteral(OWZX_CAD_SOURCE_DIR)).filePath(relScript);
  if (QFileInfo::exists(srcScript))
    return QDir::cleanPath(srcScript);
#endif

  return {};
}

void CadParametricService::setTimeoutMs(int timeoutMs) {
  timeoutMs_ = std::max(50, timeoutMs);
}

void CadParametricService::setBedDimensions(double widthMm, double depthMm,
                                            double heightMm) {
  if (widthMm > 0.0)
    bedWidthMm_ = widthMm;
  if (depthMm > 0.0)
    bedDepthMm_ = depthMm;
  if (heightMm >= 0.0)
    bedHeightMm_ = heightMm;
}

bool CadParametricService::isEnvironmentAvailable(QString *reason,
                                                  bool probeImport) const {
  const QString runner = resolveRunnerScriptPath();
  if (runner.isEmpty() || !QFileInfo::exists(runner)) {
    if (reason)
      *reason = QStringLiteral("Sandbox runner script not found (scripts/cad/run_build123d_sandbox.py)");
    return false;
  }
  const QString py = resolvePythonExecutable();
  if (py.isEmpty() || !QFileInfo::exists(py)) {
    if (reason)
      *reason = QStringLiteral("Python interpreter not found");
    return false;
  }
  if (probeImport) {
    QProcess probe;
    probe.setProgram(py);
    probe.setArguments({QStringLiteral("-c"), QStringLiteral("import build123d")});
    probe.start();
    if (!probe.waitForStarted(3000) || !probe.waitForFinished(10000) ||
        probe.exitCode() != 0) {
      if (reason) {
        const QString err = QString::fromUtf8(probe.readAllStandardError()).trimmed();
        *reason = err.isEmpty()
                      ? QStringLiteral("build123d package is not installed in %1").arg(py)
                      : QStringLiteral("build123d import failed in %1: %2").arg(py, err);
      }
      return false;
    }
  }
  return true;
}

void CadParametricService::evaluateBedFit(CadGeometryCheck &geo,
                                          double bedWidthMm,
                                          double bedDepthMm,
                                          double bedHeightMm) {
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

QString CadParametricService::allocateRunDirectory() const {
  if (!workRootDir_ || !workRootDir_->isValid())
    return {};
  const quint64 seq = ++runSeq_;
  const QString dir = QDir(workRootDir_->path())
                          .filePath(QStringLiteral("run_%1").arg(seq));
  if (!QDir().mkpath(dir))
    return {};
  return dir;
}

CadBuildResult CadParametricService::executeScript(
    const QString &script, const QString &modelName,
    const QVariantMap &paramOverrides, double stlTolerance,
    double stlAngularTolerance, bool checkOnly) const {
  double bedW = bedWidthMm_;
  double bedD = bedDepthMm_;
  if (project_) {
    if (project_->bedWidthMm() > 0)
      bedW = double(project_->bedWidthMm());
    if (project_->bedDepthMm() > 0)
      bedD = double(project_->bedDepthMm());
  }

  return runSandboxProcess(resolvePythonExecutable(), resolveRunnerScriptPath(),
                           allocateRunDirectory(), script, modelName,
                           paramOverrides, stlTolerance, stlAngularTolerance,
                           checkOnly, timeoutMs_, bedW, bedD, bedHeightMm_);
}

QString CadParametricService::registerRecord(const CadBuildResult &buildResult,
                                             const QString &script,
                                             quint64 stableId,
                                             int objectIndex) {
  CadParametricRecord rec;
  rec.cadId = QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
  rec.stableId = stableId;
  rec.lastObjectIndex = objectIndex;
  rec.name = buildResult.name;
  rec.script = script;
  rec.params = buildResult.params;
  rec.paramSchema = buildResult.paramSchema;
  rec.stepPath = buildResult.stepPath;
  rec.stlPath = buildResult.stlPath;
  rec.geometry = buildResult.geometry;
  rec.revision = 1;

  records_.insert(rec.cadId, rec);
  recordOrder_.append(rec.cadId);
  emit recordsChanged();
  return rec.cadId;
}

bool CadParametricService::updateRecordFromBuild(
    const QString &cadId, const CadBuildResult &buildResult, quint64 stableId,
    int objectIndex) {
  auto it = records_.find(cadId);
  if (it == records_.end())
    return false;
  CadParametricRecord &rec = it.value();
  if (stableId != 0)
    rec.stableId = stableId;
  if (objectIndex >= 0)
    rec.lastObjectIndex = objectIndex;
  rec.params = buildResult.params;
  rec.paramSchema = buildResult.paramSchema;
  rec.stepPath = buildResult.stepPath;
  rec.stlPath = buildResult.stlPath;
  rec.geometry = buildResult.geometry;
  rec.revision += 1;
  emit recordUpdated(cadId);
  emit recordsChanged();
  return true;
}

bool CadParametricService::restoreRecordSnapshot(
    const QString &cadId, const CadParametricRecord &snapshot) {
  if (cadId.isEmpty())
    return false;
  if (!records_.contains(cadId))
    recordOrder_.append(cadId);
  records_.insert(cadId, snapshot);
  emit recordUpdated(cadId);
  emit recordsChanged();
  return true;
}

int CadParametricService::resolveObjectIndex(
    const CadParametricRecord &record) const {
  if (!project_)
    return -1;
  if (record.stableId != 0) {
    const int n = project_->modelCount();
    for (int i = 0; i < n; ++i) {
      if (project_->objectStableId(i) == record.stableId)
        return i;
    }
  }
  const QStringList names = project_->objectNames();
  if (record.lastObjectIndex >= 0 && record.lastObjectIndex < names.size() &&
      names.at(record.lastObjectIndex) == record.name) {
    return record.lastObjectIndex;
  }
  int matched = -1;
  int matchCount = 0;
  for (int i = 0; i < names.size(); ++i) {
    if (names.at(i) == record.name) {
      matched = i;
      ++matchCount;
    }
  }
  return matchCount == 1 ? matched : -1;
}

std::optional<CadParametricRecord> CadParametricService::recordByCadId(
    const QString &cadId) const {
  auto it = records_.constFind(cadId);
  if (it == records_.constEnd())
    return std::nullopt;
  return it.value();
}

std::optional<CadParametricRecord> CadParametricService::recordForObject(
    int objectIndex) const {
  if (!project_ || objectIndex < 0 || objectIndex >= project_->modelCount())
    return std::nullopt;
  const quint64 sid = project_->objectStableId(objectIndex);
  if (sid != 0) {
    for (const QString &id : recordOrder_) {
      const CadParametricRecord &rec = records_.value(id);
      if (rec.stableId == sid)
        return rec;
    }
  }
  const QString objName = project_->objectNames().value(objectIndex);
  if (!objName.isEmpty()) {
    for (auto it = recordOrder_.crbegin(); it != recordOrder_.crend(); ++it) {
      const CadParametricRecord &rec = records_.value(*it);
      if (rec.name == objName && resolveObjectIndex(rec) == objectIndex)
        return rec;
    }
  }
  return std::nullopt;
}

QList<CadParametricRecord> CadParametricService::allRecords() const {
  QList<CadParametricRecord> out;
  out.reserve(recordOrder_.size());
  for (const QString &id : recordOrder_) {
    if (records_.contains(id))
      out.append(records_.value(id));
  }
  return out;
}

void CadParametricService::clearRecords() {
  if (records_.isEmpty())
    return;
  records_.clear();
  recordOrder_.clear();
  emit recordsChanged();
}

QVariantMap CadParametricService::parametricInfoForObject(int objectIndex) const {
  const auto rec = recordForObject(objectIndex);
  if (!rec.has_value())
    return {};
  return rec->toVariantMap(objectIndex);
}

QVariantList CadParametricService::parametricSchemaForObject(int objectIndex) const {
  const auto rec = recordForObject(objectIndex);
  if (!rec.has_value())
    return {};
  QVariantList out;
  for (const CadParamDescriptor &p : rec->paramSchema)
    out.append(p.toVariantMap());
  return out;
}

QVariantMap CadParametricService::effectiveMergedParams(
    const QVariantMap &baseParams, const QVariantMap &overrides,
    QString *errorOut) {
  QVariantMap merged = baseParams;
  for (auto it = overrides.cbegin(); it != overrides.cend(); ++it) {
    if (!baseParams.contains(it.key())) {
      if (errorOut) {
        *errorOut = QStringLiteral("Unknown parameter '%1'").arg(it.key());
      }
      return {};
    }
    merged.insert(it.key(), it.value());
  }
  return merged;
}

void CadParametricService::requestAsyncParamUpdate(
    const QString &cadId, const QVariantMap &newParams) {
  const auto rec = recordByCadId(cadId);
  if (!rec.has_value()) {
    emit asyncBuildFailed(cadId, QStringLiteral("Unknown parametric CAD id: %1").arg(cadId));
    return;
  }

  QString mergeErr;
  const QVariantMap merged = effectiveMergedParams(rec->params, newParams, &mergeErr);
  if (!mergeErr.isEmpty()) {
    emit asyncBuildFailed(cadId, mergeErr);
    return;
  }

  const quint64 gen = ++asyncGeneration_;
  if (!busy_) {
    busy_ = true;
    emit busyChanged();
  }

  const QString pyExe = resolvePythonExecutable();
  const QString runner = resolveRunnerScriptPath();
  const QString outDir = allocateRunDirectory();
  const QString script = rec->script;
  const QString name = rec->name;
  const int timeout = timeoutMs_;
  const double bedW = (project_ && project_->bedWidthMm() > 0)
                          ? double(project_->bedWidthMm())
                          : bedWidthMm_;
  const double bedD = (project_ && project_->bedDepthMm() > 0)
                          ? double(project_->bedDepthMm())
                          : bedDepthMm_;
  const double bedH = bedHeightMm_;

  QPointer<CadParametricService> self(this);
  (void)QtConcurrent::run([self, gen, cadId, pyExe, runner, outDir, script, name,
                           merged, timeout, bedW, bedD, bedH]() {
    CadBuildResult result = runSandboxProcess(
        pyExe, runner, outDir, script, name, merged, 0.005, 0.1, false,
        timeout, bedW, bedD, bedH);
    result.cadId = cadId;

    if (!self)
      return;
    QMetaObject::invokeMethod(
        self.data(),
        [self, gen, cadId, result]() {
          if (!self || gen != self->asyncGeneration_.load())
            return;  // Drop stale worker result cleanly.
          if (self->busy_) {
            self->busy_ = false;
            emit self->busyChanged();
          }
          if (result.ok)
            emit self->asyncBuildCompleted(cadId, result);
          else
            emit self->asyncBuildFailed(cadId, result.error);
        },
        Qt::QueuedConnection);
  });
}

void CadParametricService::cancelAsyncUpdate() {
  ++asyncGeneration_;
  if (busy_) {
    busy_ = false;
    emit busyChanged();
  }
}

}  // namespace OWzx
