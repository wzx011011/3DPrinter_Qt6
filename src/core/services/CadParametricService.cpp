#include "core/services/CadParametricService.h"
#include "core/services/CadQuadViewRenderer.h"

#include "core/services/ProjectService.h"

#include <QUrl>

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

QJsonObject CadBuildStep::toJson() const {
  QJsonObject o;
  o.insert(QStringLiteral("index"), index);
  o.insert(QStringLiteral("title"), title);
  o.insert(QStringLiteral("stlPath"), stlPath);
  o.insert(QStringLiteral("triangleCount"), triangleCount);
  o.insert(QStringLiteral("volumeCm3"), volumeCm3);
  o.insert(QStringLiteral("elapsedMs"), elapsedMs);
  return o;
}

QVariantMap CadBuildStep::toVariantMap() const {
  return toJson().toVariantMap();
}

QJsonObject CadBuildResult::toJson() const {
  QJsonObject o;
  o.insert(QStringLiteral("ok"), ok);
  o.insert(QStringLiteral("engine"), engine.isEmpty() ? QStringLiteral("build123d") : engine);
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
  if (!engineVersion.isEmpty())
    o.insert(QStringLiteral("engineVersion"), engineVersion);
  o.insert(QStringLiteral("params"), QJsonObject::fromVariantMap(params));
  QJsonArray schemaArr;
  for (const CadParamDescriptor &p : paramSchema)
    schemaArr.append(p.toJson());
  o.insert(QStringLiteral("paramSchema"), schemaArr);
  if (!buildSteps.isEmpty()) {
    QJsonArray stepsArr;
    for (const CadBuildStep &s : buildSteps)
      stepsArr.append(s.toJson());
    o.insert(QStringLiteral("buildSteps"), stepsArr);
  }
  if (geometry.valid)
    o.insert(QStringLiteral("geometry"), geometry.toJson());
  o.insert(QStringLiteral("elapsedMs"), elapsedMs);
  return o;
}

QJsonObject CadParametricRecord::toJson(int resolvedObjectIndex) const {
  QJsonObject o;
  o.insert(QStringLiteral("cadId"), cadId);
  o.insert(QStringLiteral("engine"), engine.isEmpty() ? QStringLiteral("build123d") : engine);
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
  QJsonArray stepsArr;
  for (const CadBuildStep &s : buildSteps)
    stepsArr.append(s.toJson());
  o.insert(QStringLiteral("buildSteps"), stepsArr);
  o.insert(QStringLiteral("geometry"), geometry.toJson());
  return o;
}

QVariantMap CadParametricRecord::toVariantMap(int resolvedObjectIndex) const {
  return toJson(resolvedObjectIndex).toVariantMap();
}

// ── CadParametricService ─────────────────────────────────────────────────────

CadParametricService::CadParametricService(ProjectService *project,
                                           QObject *parent)
    : QObject(parent) {
  qRegisterMetaType<OWzx::CadBuildResult>("OWzx::CadBuildResult");
  qRegisterMetaType<OWzx::CadQuadViewSnapshot>("OWzx::CadQuadViewSnapshot");
  timelineTimer_ = new QTimer(this);
  timelineTimer_->setInterval(550);
  connect(timelineTimer_, &QTimer::timeout, this,
          &CadParametricService::advanceTimelineStep);
  workRootDir_ = std::make_unique<QTemporaryDir>(
      QDir::temp().filePath(QStringLiteral("owzx_cad_XXXXXX")));
  setProjectService(project);
}

void CadParametricService::setProjectService(ProjectService *project) {
  if (project_ == project)
    return;
  if (projectDestroyedConn_)
    disconnect(projectDestroyedConn_);
  if (project_)
    project_->setParametricCadPersistence({}, {});
  project_ = project;
  if (project_) {
    QPointer<CadParametricService> self(this);
    projectDestroyedConn_ = connect(project_, &QObject::destroyed, this,
                                    [this]() { project_ = nullptr; });
    project_->setParametricCadPersistence(
        [self]() -> QByteArray {
          return self ? self->serializeRecordsToJson() : QByteArray{};
        },
        [self](const QByteArray &bytes) {
          if (self)
            self->restoreRecordsFromJson(bytes);
        });
  }
}

CadParametricService::~CadParametricService() {
  if (timelineTimer_)
    timelineTimer_->stop();
  if (projectDestroyedConn_)
    disconnect(projectDestroyedConn_);
  if (project_)
    project_->setParametricCadPersistence({}, {});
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
  return resolveRelativeCadAsset(
      runnerScriptPath_, "OWZX_CAD_RUNNER_SCRIPT",
      QStringLiteral("scripts/cad/run_build123d_sandbox.py"));
}

void CadParametricService::setNodeExecutable(const QString &nodePath) {
  nodeExecutable_ = nodePath.trimmed();
}

QString CadParametricService::resolveNodeExecutable() const {
  if (!nodeExecutable_.isEmpty() && QFileInfo::exists(nodeExecutable_))
    return nodeExecutable_;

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

void CadParametricService::setThreejsRunnerScriptPath(const QString &scriptPath) {
  threejsRunnerScriptPath_ = scriptPath.trimmed();
}

QString CadParametricService::resolveThreejsRunnerScriptPath() const {
  return resolveRelativeCadAsset(
      threejsRunnerScriptPath_, "OWZX_THREEJS_RUNNER_SCRIPT",
      QStringLiteral("scripts/cad/run_threejs_sandbox.mjs"));
}

QString CadParametricService::resolveThreejsNodeModulesDir() const {
  QStringList candidates;
  const QString envModules = qEnvironmentVariable("OWZX_THREEJS_NODE_MODULES").trimmed();
  if (!envModules.isEmpty()) {
    candidates << envModules << QDir(envModules).filePath(QStringLiteral("node_modules"));
  }
  const QString envSandboxDir = qEnvironmentVariable("OWZX_THREEJS_SANDBOX_DIR").trimmed();
  if (!envSandboxDir.isEmpty()) {
    candidates << QDir(envSandboxDir).filePath(QStringLiteral("node_modules"));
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

bool CadParametricService::isThreejsEnvironmentAvailable(QString *reason,
                                                         bool probeModules) const {
  const QString runner = resolveThreejsRunnerScriptPath();
  if (runner.isEmpty() || !QFileInfo::exists(runner)) {
    if (reason)
      *reason = QStringLiteral("Three.js sandbox runner script not found (scripts/cad/run_threejs_sandbox.mjs)");
    return false;
  }
  const QString node = resolveNodeExecutable();
  if (node.isEmpty() || !QFileInfo::exists(node)) {
    if (reason)
      *reason = QStringLiteral("Node.js executable not found");
    return false;
  }
  const QString nodeModules = resolveThreejsNodeModulesDir();
  if (nodeModules.isEmpty()) {
    if (reason)
      *reason = QStringLiteral("three / manifold-3d packages not found in ~/.cache/owzx-threejs-sandbox");
    return false;
  }
  if (probeModules) {
    QProcess probe;
    probe.setProgram(node);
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
    env.insert(QStringLiteral("OWZX_THREEJS_NODE_MODULES"), nodeModules);
    probe.setProcessEnvironment(env);
    probe.start();
    if (!probe.waitForStarted(3000) || !probe.waitForFinished(10000) ||
        probe.exitCode() != 0) {
      if (reason) {
        const QString err = QString::fromUtf8(probe.readAllStandardError()).trimmed();
        *reason = err.isEmpty()
                      ? QStringLiteral("three/manifold-3d probe failed in %1").arg(node)
                      : QStringLiteral("three/manifold-3d import failed in %1: %2").arg(node, err);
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
    double stlAngularTolerance, bool checkOnly,
    const QString &engine) const {
  double bedW = bedWidthMm_;
  double bedD = bedDepthMm_;
  if (project_) {
    if (project_->bedWidthMm() > 0)
      bedW = double(project_->bedWidthMm());
    if (project_->bedDepthMm() > 0)
      bedD = double(project_->bedDepthMm());
  }

  const QString normEngine = normalizeCadEngine(engine);
  const bool isThreejs = (normEngine == QLatin1String("threejs"));
  const QString runtimeExe = isThreejs ? resolveNodeExecutable() : resolvePythonExecutable();
  const QString runner = isThreejs ? resolveThreejsRunnerScriptPath() : resolveRunnerScriptPath();
  const QString nodeModules = isThreejs ? resolveThreejsNodeModulesDir() : QString();

  return runSandboxProcess(normEngine, runtimeExe, runner, nodeModules,
                           allocateRunDirectory(), script, modelName,
                           paramOverrides, stlTolerance, stlAngularTolerance,
                           checkOnly, timeoutMs_, bedW, bedD, bedHeightMm_);
}

QString CadParametricService::registerRecord(const CadBuildResult &buildResult,
                                             const QString &script,
                                             quint64 stableId,
                                             int objectIndex) {
  closeTimeline(true);
  CadParametricRecord rec;
  rec.cadId = QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
  rec.engine = normalizeCadEngine(buildResult.engine);
  rec.stableId = stableId;
  rec.lastObjectIndex = objectIndex;
  rec.name = buildResult.name;
  rec.script = script;
  rec.initialParams = buildResult.params;
  rec.params = buildResult.params;
  rec.paramSchema = buildResult.paramSchema;
  rec.buildSteps = buildResult.buildSteps;
  rec.stepPath = buildResult.stepPath;
  rec.stlPath = buildResult.stlPath;
  rec.geometry = buildResult.geometry;
  rec.revision = 1;

  records_.insert(rec.cadId, rec);
  recordOrder_.append(rec.cadId);
  if (!rec.stlPath.isEmpty() && QFileInfo::exists(rec.stlPath)) {
    const CadQuadViewSnapshot snap =
        renderStlQuadViews(rec.stlPath, objectIndex, stableId, 320);
    if (snap.available)
      quadViewCache_.insert(rec.cadId, snap);
  }
  if (!lastError_.isEmpty()) {
    lastError_.clear();
    emit lastErrorChanged();
  }
  emit recordsChanged();
  if (rec.buildSteps.size() > 1) {
    startTimelineReplay(rec.cadId, true);
    emit timelineFocusRequested(objectIndex);
  }
  return rec.cadId;
}

bool CadParametricService::updateRecordFromBuild(
    const QString &cadId, const CadBuildResult &buildResult, quint64 stableId,
    int objectIndex) {
  closeTimeline(false);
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
  if (!buildResult.buildSteps.isEmpty())
    rec.buildSteps = buildResult.buildSteps;
  rec.stepPath = buildResult.stepPath;
  rec.stlPath = buildResult.stlPath;
  rec.geometry = buildResult.geometry;
  rec.revision += 1;
  if (!rec.stlPath.isEmpty() && QFileInfo::exists(rec.stlPath)) {
    const CadQuadViewSnapshot snap =
        renderStlQuadViews(rec.stlPath, rec.lastObjectIndex, rec.stableId, 320);
    if (snap.available)
      quadViewCache_.insert(cadId, snap);
  }
  if (!lastError_.isEmpty()) {
    lastError_.clear();
    emit lastErrorChanged();
  }
  emit recordUpdated(cadId);
  emit recordsChanged();
  return true;
}

bool CadParametricService::restoreRecordSnapshot(
    const QString &cadId, const CadParametricRecord &snapshot) {
  if (cadId.isEmpty())
    return false;
  closeTimeline(false);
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
  closeTimeline(false);
  if (records_.isEmpty() && quadViewCache_.isEmpty())
    return;
  records_.clear();
  recordOrder_.clear();
  quadViewCache_.clear();
  if (!lastError_.isEmpty()) {
    lastError_.clear();
    emit lastErrorChanged();
  }
  emit recordsChanged();
}

QVariantMap CadParametricService::parametricInfoForObject(int objectIndex) const {
  const auto rec = recordForObject(objectIndex);
  if (!rec.has_value())
    return {};
  QVariantMap map = rec->toVariantMap(objectIndex);
  map.insert(QStringLiteral("hasStep"), !rec->stepPath.isEmpty() && QFileInfo::exists(rec->stepPath));
  map.insert(QStringLiteral("quadViews"), quadViewDataUris(rec->cadId));
  return map;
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

QVariantMap CadParametricService::activeRecordInfo(int selectedObjectIndex) const {
  if (selectedObjectIndex >= 0) {
    if (const auto rec = recordForObject(selectedObjectIndex)) {
      QVariantMap map = rec->toVariantMap(selectedObjectIndex);
      map.insert(QStringLiteral("hasStep"), !rec->stepPath.isEmpty() && QFileInfo::exists(rec->stepPath));
      map.insert(QStringLiteral("quadViews"), quadViewDataUris(rec->cadId));
      return map;
    }
  }
  for (auto it = recordOrder_.crbegin(); it != recordOrder_.crend(); ++it) {
    const auto recIt = records_.constFind(*it);
    if (recIt == records_.constEnd())
      continue;
    const CadParametricRecord &rec = recIt.value();
    const int idx = resolveObjectIndex(rec);
    if (project_ && idx < 0)
      continue;
    QVariantMap map = rec.toVariantMap(idx);
    map.insert(QStringLiteral("hasStep"), !rec.stepPath.isEmpty() && QFileInfo::exists(rec.stepPath));
    map.insert(QStringLiteral("quadViews"), quadViewDataUris(rec.cadId));
    return map;
  }
  return {};
}

void CadParametricService::cacheQuadViewSnapshot(
    const QString &cadId, const CadQuadViewSnapshot &snapshot) {
  if (cadId.isEmpty() || !snapshot.available)
    return;
  quadViewCache_.insert(cadId, snapshot);
  emit recordUpdated(cadId);
}

std::optional<CadQuadViewSnapshot> CadParametricService::cachedQuadViewSnapshot(
    const QString &cadId) const {
  const auto it = quadViewCache_.constFind(cadId);
  if (it == quadViewCache_.constEnd())
    return std::nullopt;
  return it.value();
}

QVariantList CadParametricService::quadViewDataUris(const QString &cadId) const {
  QVariantList out;
  const auto it = quadViewCache_.constFind(cadId);
  if (it == quadViewCache_.constEnd() || !it.value().available)
    return out;
  for (const CadRenderedView &v : it.value().views) {
    QVariantMap item;
    item.insert(QStringLiteral("view"), v.viewName);
    item.insert(QStringLiteral("label"), v.label);
    item.insert(QStringLiteral("width"), v.width);
    item.insert(QStringLiteral("height"), v.height);
    item.insert(QStringLiteral("dataUri"),
                QStringLiteral("data:image/png;base64,") + v.base64Png);
    out.append(item);
  }
  return out;
}

QVariantMap CadParametricService::environmentStatus(bool probeImport) const {
  QVariantMap out;
  const QString py = resolvePythonExecutable();
  const QString runner = resolveRunnerScriptPath();
  QString reason;
  const bool ok = isEnvironmentAvailable(&reason, probeImport);
  QString version;
  if (ok && probeImport && !py.isEmpty()) {
    QProcess p;
    p.setProgram(py);
    p.setArguments({QStringLiteral("-c"),
                    QStringLiteral("import build123d; print(getattr(build123d, '__version__', 'installed'))")});
    p.start();
    if (p.waitForStarted(2000) && p.waitForFinished(5000) && p.exitCode() == 0)
      version = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
  }
  out.insert(QStringLiteral("available"), ok);
  out.insert(QStringLiteral("pythonPath"), py);
  out.insert(QStringLiteral("runnerPath"), runner);
  out.insert(QStringLiteral("build123dVersion"), version);
  out.insert(QStringLiteral("reason"), reason);
  out.insert(QStringLiteral("installCommand"),
             QStringLiteral("uv venv ~/.cache/owzx-cad-venv --python 3.12 && uv pip install --python ~/.cache/owzx-cad-venv/bin/python build123d"));

  QString threejsReason;
  const bool threejsOk = isThreejsEnvironmentAvailable(&threejsReason, probeImport);
  out.insert(QStringLiteral("threejsAvailable"), threejsOk);
  out.insert(QStringLiteral("nodePath"), resolveNodeExecutable());
  out.insert(QStringLiteral("threejsRunnerPath"), resolveThreejsRunnerScriptPath());
  out.insert(QStringLiteral("threejsNodeModulesDir"), resolveThreejsNodeModulesDir());
  out.insert(QStringLiteral("threejsReason"), threejsReason);
  return out;
}

bool CadParametricService::exportStepToPath(const QString &cadId,
                                            const QString &destPath) const {
  const auto rec = recordByCadId(cadId);
  if (!rec.has_value() || rec->stepPath.isEmpty() || !QFileInfo::exists(rec->stepPath))
    return false;
  QString target = destPath.trimmed();
  if (target.startsWith(QStringLiteral("file://")))
    target = QUrl(target).toLocalFile();
  if (target.isEmpty())
    return false;
  if (!target.endsWith(QStringLiteral(".step"), Qt::CaseInsensitive) &&
      !target.endsWith(QStringLiteral(".stp"), Qt::CaseInsensitive)) {
    target += QStringLiteral(".step");
  }
  if (QFileInfo::exists(target))
    QFile::remove(target);
  return QFile::copy(rec->stepPath, target);
}

void CadParametricService::resetParamsToInitial(const QString &cadId) {
  const auto rec = recordByCadId(cadId);
  if (!rec.has_value() || rec->initialParams.isEmpty())
    return;
  requestAsyncParamUpdate(cadId, rec->initialParams);
}

QByteArray CadParametricService::serializeRecordsToJson() const {
  QJsonArray arr;
  for (const QString &id : recordOrder_) {
    const auto it = records_.constFind(id);
    if (it == records_.constEnd())
      continue;
    const CadParametricRecord &rec = it.value();
    const int idx = resolveObjectIndex(rec);
    if (project_ && idx < 0)
      continue;  // Skip deleted objects when saving 3MF.
    QJsonObject obj;
    obj.insert(QStringLiteral("cadId"), rec.cadId);
    obj.insert(QStringLiteral("engine"), rec.engine.isEmpty() ? QStringLiteral("build123d") : rec.engine);
    obj.insert(QStringLiteral("name"), rec.name);
    obj.insert(QStringLiteral("objectIndex"), idx);
    obj.insert(QStringLiteral("script"), rec.script);
    obj.insert(QStringLiteral("initialParams"), QJsonObject::fromVariantMap(rec.initialParams));
    obj.insert(QStringLiteral("params"), QJsonObject::fromVariantMap(rec.params));
    QJsonArray schema;
    for (const CadParamDescriptor &d : rec.paramSchema)
      schema.append(d.toJson());
    obj.insert(QStringLiteral("paramSchema"), schema);
    obj.insert(QStringLiteral("geometry"), rec.geometry.toJson());
    obj.insert(QStringLiteral("revision"), rec.revision);
    arr.append(obj);
  }
  if (arr.isEmpty())
    return {};
  QJsonObject root;
  root.insert(QStringLiteral("version"), 1);
  root.insert(QStringLiteral("records"), arr);
  return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

int CadParametricService::restoreRecordsFromJson(const QByteArray &jsonBytes) {
  clearRecords();
  if (jsonBytes.trimmed().isEmpty())
    return 0;
  QJsonParseError err;
  const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &err);
  if (err.error != QJsonParseError::NoError || !doc.isObject())
    return 0;
  const QJsonArray arr = doc.object().value(QStringLiteral("records")).toArray();
  int restored = 0;
  for (const QJsonValue &val : arr) {
    const QJsonObject obj = val.toObject();
    CadParametricRecord rec;
    rec.cadId = obj.value(QStringLiteral("cadId")).toString();
    rec.engine = normalizeCadEngine(obj.value(QStringLiteral("engine")).toString(QStringLiteral("build123d")));
    rec.name = obj.value(QStringLiteral("name")).toString();
    rec.script = obj.value(QStringLiteral("script")).toString();
    if (rec.cadId.isEmpty() || rec.script.isEmpty())
      continue;
    rec.lastObjectIndex = obj.value(QStringLiteral("objectIndex")).toInt(-1);
    rec.params = obj.value(QStringLiteral("params")).toObject().toVariantMap();
    rec.initialParams = obj.value(QStringLiteral("initialParams")).toObject().toVariantMap();
    if (rec.initialParams.isEmpty())
      rec.initialParams = rec.params;
    rec.revision = std::max(1, obj.value(QStringLiteral("revision")).toInt(1));

    const QJsonArray schemaArr = obj.value(QStringLiteral("paramSchema")).toArray();
    for (const QJsonValue &sv : schemaArr) {
      const QJsonObject so = sv.toObject();
      CadParamDescriptor d;
      d.name = so.value(QStringLiteral("name")).toString();
      d.type = so.value(QStringLiteral("type")).toString(QStringLiteral("number"));
      d.value = so.value(QStringLiteral("value")).toVariant();
      if (so.contains(QStringLiteral("min"))) d.minValue = so.value(QStringLiteral("min")).toVariant();
      if (so.contains(QStringLiteral("max"))) d.maxValue = so.value(QStringLiteral("max")).toVariant();
      if (so.contains(QStringLiteral("step"))) d.step = so.value(QStringLiteral("step")).toVariant();
      d.unit = so.value(QStringLiteral("unit")).toString();
      d.label = so.value(QStringLiteral("label")).toString(d.name);
      d.inferredBounds = so.value(QStringLiteral("inferredBounds")).toBool();
      if (!d.name.isEmpty())
        rec.paramSchema.append(d);
    }

    const QJsonObject go = obj.value(QStringLiteral("geometry")).toObject();
    rec.geometry.valid = go.value(QStringLiteral("valid")).toBool();
    const QJsonArray sz = go.value(QStringLiteral("sizeMm")).toArray();
    if (sz.size() == 3)
      rec.geometry.sizeMm = QVector3D(float(sz[0].toDouble()), float(sz[1].toDouble()), float(sz[2].toDouble()));
    rec.geometry.volumeMm3 = go.value(QStringLiteral("volumeMm3")).toDouble();
    rec.geometry.volumeCm3 = go.value(QStringLiteral("volumeCm3")).toDouble();
    rec.geometry.triangleCount = go.value(QStringLiteral("triangleCount")).toInt();
    rec.geometry.watertight = go.value(QStringLiteral("watertight")).toBool();
    rec.geometry.fitsBed = go.value(QStringLiteral("fitsBed")).toBool();

    if (project_) {
      int matchedIdx = -1;
      const QStringList names = project_->objectNames();
      if (rec.lastObjectIndex >= 0 && rec.lastObjectIndex < names.size() &&
          names.at(rec.lastObjectIndex) == rec.name) {
        matchedIdx = rec.lastObjectIndex;
      } else {
        for (int i = 0; i < names.size(); ++i) {
          if (names.at(i) == rec.name) {
            matchedIdx = i;
            break;
          }
        }
      }
      if (matchedIdx >= 0) {
        rec.lastObjectIndex = matchedIdx;
        rec.stableId = project_->objectStableId(matchedIdx);
      }
    }

    records_.insert(rec.cadId, rec);
    recordOrder_.append(rec.cadId);
    ++restored;
  }
  if (restored > 0)
    emit recordsChanged();
  return restored;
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
  closeTimeline(true);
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

  const QString engine = normalizeCadEngine(rec->engine);
  const bool isThreejs = (engine == QLatin1String("threejs"));
  const QString runtimeExe = isThreejs ? resolveNodeExecutable() : resolvePythonExecutable();
  const QString runner = isThreejs ? resolveThreejsRunnerScriptPath() : resolveRunnerScriptPath();
  const QString nodeModules = isThreejs ? resolveThreejsNodeModulesDir() : QString();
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
  (void)QtConcurrent::run([self, gen, cadId, engine, runtimeExe, runner, nodeModules,
                           outDir, script, name, merged, timeout, bedW, bedD, bedH]() {
    CadBuildResult result = runSandboxProcess(
        engine, runtimeExe, runner, nodeModules, outDir, script, name, merged,
        0.005, 0.1, false, timeout, bedW, bedD, bedH);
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
          if (result.ok) {
            if (!self->lastError_.isEmpty()) {
              self->lastError_.clear();
              emit self->lastErrorChanged();
            }
            emit self->asyncBuildCompleted(cadId, result);
          } else {
            self->lastError_ = result.error;
            emit self->lastErrorChanged();
            emit self->asyncBuildFailed(cadId, result.error);
          }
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

int CadParametricService::activeTimelineStepCount() const {
  if (activeTimelineCadId_.isEmpty())
    return 0;
  const auto it = records_.constFind(activeTimelineCadId_);
  return it != records_.constEnd() ? it.value().buildSteps.size() : 0;
}

QVariantList CadParametricService::activeTimelineSteps() const {
  QVariantList out;
  if (activeTimelineCadId_.isEmpty())
    return out;
  const auto it = records_.constFind(activeTimelineCadId_);
  if (it == records_.constEnd())
    return out;
  out.reserve(it.value().buildSteps.size());
  for (const CadBuildStep &step : it.value().buildSteps)
    out.append(step.toVariantMap());
  return out;
}

QString CadParametricService::activeTimelineTitle() const {
  if (activeTimelineCadId_.isEmpty() || activeTimelineStep_ < 0)
    return {};
  const auto it = records_.constFind(activeTimelineCadId_);
  if (it == records_.constEnd() ||
      activeTimelineStep_ >= it.value().buildSteps.size()) {
    return {};
  }
  return it.value().buildSteps.at(activeTimelineStep_).title;
}

void CadParametricService::startTimelineReplay(const QString &cadId,
                                                 bool autoPlay) {
  if (timelineTimer_)
    timelineTimer_->stop();

  const auto rec = recordByCadId(cadId);
  if (!rec.has_value() || rec->buildSteps.isEmpty()) {
    closeTimeline(false);
    return;
  }

  activeTimelineCadId_ = cadId;
  activeTimelineStep_ = 0;
  timelineVisible_ = true;
  timelinePlaying_ = autoPlay && rec->buildSteps.size() > 1;
  emit timelineChanged();

  const int objIdx = resolveObjectIndex(*rec);
  const QString &stepStl = rec->buildSteps.first().stlPath;
  if (objIdx >= 0 && !stepStl.isEmpty() && QFileInfo::exists(stepStl))
    emit timelineStepMeshRequested(objIdx, stepStl);

  if (timelinePlaying_ && timelineTimer_)
    timelineTimer_->start(550);
}

void CadParametricService::selectTimelineStep(int stepIndex) {
  if (!timelineVisible_ || activeTimelineCadId_.isEmpty())
    return;
  const auto rec = recordByCadId(activeTimelineCadId_);
  if (!rec.has_value() || stepIndex < 0 ||
      stepIndex >= rec->buildSteps.size()) {
    return;
  }

  if (timelineTimer_)
    timelineTimer_->stop();
  timelinePlaying_ = false;
  activeTimelineStep_ = stepIndex;
  emit timelineChanged();

  const int objIdx = resolveObjectIndex(*rec);
  const QString &stepStl = rec->buildSteps.at(stepIndex).stlPath;
  if (objIdx >= 0 && !stepStl.isEmpty() && QFileInfo::exists(stepStl))
    emit timelineStepMeshRequested(objIdx, stepStl);
}

void CadParametricService::toggleTimelinePlay() {
  if (!timelineVisible_ || activeTimelineCadId_.isEmpty())
    return;
  const auto rec = recordByCadId(activeTimelineCadId_);
  if (!rec.has_value() || rec->buildSteps.size() <= 1)
    return;

  if (timelinePlaying_) {
    if (timelineTimer_)
      timelineTimer_->stop();
    timelinePlaying_ = false;
    emit timelineChanged();
    return;
  }

  if (activeTimelineStep_ >= rec->buildSteps.size() - 1) {
    startTimelineReplay(activeTimelineCadId_, true);
    return;
  }

  timelinePlaying_ = true;
  emit timelineChanged();
  if (timelineTimer_)
    timelineTimer_->start(550);
}

void CadParametricService::closeTimeline(bool restoreFinal) {
  if (timelineTimer_)
    timelineTimer_->stop();

  const bool hadState =
      timelineVisible_ || !activeTimelineCadId_.isEmpty() ||
      activeTimelineStep_ != -1 || timelinePlaying_;
  const QString prevCadId = activeTimelineCadId_;
  const int prevStep = activeTimelineStep_;

  int restoreObjIdx = -1;
  QString restoreStlPath;
  if (restoreFinal && !prevCadId.isEmpty()) {
    if (const auto rec = recordByCadId(prevCadId)) {
      const bool onNonFinalStep =
          rec->buildSteps.isEmpty() ||
          (prevStep >= 0 && prevStep < rec->buildSteps.size() - 1);
      if (onNonFinalStep && !rec->stlPath.isEmpty() &&
          QFileInfo::exists(rec->stlPath)) {
        restoreObjIdx = resolveObjectIndex(*rec);
        restoreStlPath = rec->stlPath;
      }
    }
  }

  activeTimelineCadId_.clear();
  activeTimelineStep_ = -1;
  timelinePlaying_ = false;
  timelineVisible_ = false;

  if (hadState)
    emit timelineChanged();
  if (restoreObjIdx >= 0 && !restoreStlPath.isEmpty())
    emit timelineStepMeshRequested(restoreObjIdx, restoreStlPath);
}

void CadParametricService::ensureFinalGeometryActive() {
  if (timelineVisible_ || activeTimelineStep_ >= 0)
    closeTimeline(true);
}

void CadParametricService::advanceTimelineStep() {
  if (!timelineVisible_ || activeTimelineCadId_.isEmpty()) {
    closeTimeline(false);
    return;
  }
  const auto rec = recordByCadId(activeTimelineCadId_);
  if (!rec.has_value() || rec->buildSteps.isEmpty()) {
    closeTimeline(false);
    return;
  }

  const int nextStep = activeTimelineStep_ + 1;
  if (nextStep >= rec->buildSteps.size()) {
    if (timelineTimer_)
      timelineTimer_->stop();
    if (timelinePlaying_) {
      timelinePlaying_ = false;
      emit timelineChanged();
    }
    return;
  }

  activeTimelineStep_ = nextStep;
  if (nextStep >= rec->buildSteps.size() - 1) {
    if (timelineTimer_)
      timelineTimer_->stop();
    timelinePlaying_ = false;
  }
  emit timelineChanged();

  const int objIdx = resolveObjectIndex(*rec);
  const QString &stepStl = rec->buildSteps.at(nextStep).stlPath;
  if (objIdx >= 0 && !stepStl.isEmpty() && QFileInfo::exists(stepStl))
    emit timelineStepMeshRequested(objIdx, stepStl);
}

}  // namespace OWzx
