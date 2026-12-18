#include "core/services/CadProjectPersistence.h"

#include "core/services/CadSandboxRunner.h"

#include <QJsonDocument>
#include <QJsonParseError>

#include <algorithm>

namespace OWzx {

// ── Shared JSON ↔ geometry vector codecs ────────────────────────────────────

namespace CadProjectPersistence {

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

}  // namespace CadProjectPersistence

// ── Cad* struct JSON codecs ──────────────────────────────────────────────────
// Defined in the persistence TU: this module owns every JSON representation
// of the Cad data structs (3mf metadata, tool payloads, VLM image blocks).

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
  o.insert(QStringLiteral("bboxMinMm"), CadProjectPersistence::vec3ToArray(bboxMinMm));
  o.insert(QStringLiteral("bboxMaxMm"), CadProjectPersistence::vec3ToArray(bboxMaxMm));
  o.insert(QStringLiteral("sizeMm"), CadProjectPersistence::vec3ToJson(sizeMm));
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

// ── .3mf Metadata/owzx_parametric_cad.json record file ─────────────────────

namespace CadProjectPersistence {

QByteArray serializeRecordsJson(const QList<CadParametricRecord> &records,
                                const RecordIndexResolver &resolveObjectIndex) {
  QJsonArray arr;
  for (const CadParametricRecord &rec : records) {
    const std::optional<int> idx = resolveObjectIndex
                                       ? resolveObjectIndex(rec)
                                       : std::optional<int>(rec.lastObjectIndex);
    if (!idx.has_value())
      continue;
    QJsonObject obj;
    obj.insert(QStringLiteral("cadId"), rec.cadId);
    obj.insert(QStringLiteral("engine"), rec.engine.isEmpty() ? QStringLiteral("build123d") : rec.engine);
    obj.insert(QStringLiteral("name"), rec.name);
    obj.insert(QStringLiteral("objectIndex"), *idx);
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

bool parseRecordsJson(const QByteArray &jsonBytes,
                      QList<CadParametricRecord> *recordsOut) {
  if (recordsOut == nullptr || jsonBytes.trimmed().isEmpty())
    return false;
  QJsonParseError err;
  const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &err);
  if (err.error != QJsonParseError::NoError || !doc.isObject())
    return false;
  const QJsonArray arr = doc.object().value(QStringLiteral("records")).toArray();
  for (const QJsonValue &val : arr) {
    const QJsonObject obj = val.toObject();
    CadParametricRecord rec;
    rec.cadId = obj.value(QStringLiteral("cadId")).toString();
    // Legacy single-engine files have no "engine" field -> "build123d".
    rec.engine = CadSandbox::normalizeCadEngine(
        obj.value(QStringLiteral("engine")).toString(QStringLiteral("build123d")));
    rec.name = obj.value(QStringLiteral("name")).toString();
    rec.script = obj.value(QStringLiteral("script")).toString();
    if (rec.cadId.isEmpty() || rec.script.isEmpty())
      continue;  // Invalid entry; unknown/extra fields are simply ignored.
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

    // Legacy files carry no "buildSteps" at all -> empty step list. Entries
    // without a usable stlPath are dropped (same rule as sandbox payloads).
    const QJsonArray stepsArr = obj.value(QStringLiteral("buildSteps")).toArray();
    for (const QJsonValue &sv : stepsArr) {
      if (!sv.isObject())
        continue;
      const QJsonObject so = sv.toObject();
      CadBuildStep step;
      step.index = so.value(QStringLiteral("index")).toInt(rec.buildSteps.size());
      step.title = so.value(QStringLiteral("title")).toString();
      step.stlPath = so.value(QStringLiteral("stlPath")).toString();
      step.triangleCount = so.value(QStringLiteral("triangleCount")).toInt(0);
      step.volumeCm3 = so.value(QStringLiteral("volumeCm3")).toDouble(0.0);
      step.elapsedMs = so.value(QStringLiteral("elapsedMs")).toInt(0);
      if (!step.stlPath.isEmpty())
        rec.buildSteps.append(step);
    }

    recordsOut->append(rec);
  }
  return true;
}

}  // namespace CadProjectPersistence

}  // namespace OWzx
