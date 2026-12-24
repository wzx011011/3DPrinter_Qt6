#include "core/services/CadProjectPersistence.h"

#include "core/services/CadSandboxRunner.h"

#include <QJsonDocument>
#include <QJsonParseError>

#include <algorithm>

namespace OWzx {

// ── Shared JSON ↔ geometry vector codecs ────────────────────────────────────

namespace CadProjectPersistence {

static QVector3D arrayToVec3(const QJsonArray &arr) {
  if (arr.size() < 3)
    return {};
  return QVector3D(float(arr.at(0).toDouble()), float(arr.at(1).toDouble()),
                   float(arr.at(2).toDouble()));
}

static QVector3D objectToVec3(const QJsonObject &obj) {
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
  g.valid = obj.value(QStringLiteral("valid")).toBool(true);
  g.bboxMinMm = arrayToVec3(obj.value(QStringLiteral("bboxMinMm")).toArray());
  g.bboxMaxMm = arrayToVec3(obj.value(QStringLiteral("bboxMaxMm")).toArray());
  const auto size = obj.value(QStringLiteral("sizeMm"));
  g.sizeMm = size.isArray() ? arrayToVec3(size.toArray()) : objectToVec3(size.toObject());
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
  g.fitsBed = obj.value(QStringLiteral("fitsBed")).toBool();
  for (const auto &axis : obj.value(QStringLiteral("exceedsBedAxes")).toArray())
    g.exceedsBedAxes.append(axis.toString());
  const auto bed = obj.value(QStringLiteral("bedMm")).toObject();
  g.bedWidthMm = bed.value(QStringLiteral("width")).toDouble();
  g.bedDepthMm = bed.value(QStringLiteral("depth")).toDouble();
  g.bedHeightMm = bed.value(QStringLiteral("height")).toDouble();
  return g;
}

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

QJsonObject CadColorPart::toJson() const {
  QJsonObject o;
  o.insert(QStringLiteral("index"), index);
  o.insert(QStringLiteral("name"), name);
  o.insert(QStringLiteral("color"), color);
  if (!stlPath.isEmpty())
    o.insert(QStringLiteral("stlPath"), stlPath);
  o.insert(QStringLiteral("triangleCount"), triangleCount);
  o.insert(QStringLiteral("volumeCm3"), volumeCm3);
  return o;
}

QVariantMap CadColorPart::toVariantMap() const {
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
  if (!colorParts.isEmpty()) {
    QJsonArray colorsArr;
    for (const CadColorPart &c : colorParts)
      colorsArr.append(c.toJson());
    o.insert(QStringLiteral("colorParts"), colorsArr);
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
  if (!colorParts.isEmpty()) {
    QJsonArray colorsArr;
    for (const CadColorPart &c : colorParts)
      colorsArr.append(c.toJson());
    o.insert(QStringLiteral("colorParts"), colorsArr);
  }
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
    if (!rec.colorParts.isEmpty()) {
      QJsonArray colorsArr;
      for (const CadColorPart &c : rec.colorParts) {
        QJsonObject co;
        co.insert(QStringLiteral("index"), c.index);
        co.insert(QStringLiteral("name"), c.name);
        co.insert(QStringLiteral("color"), c.color);
        co.insert(QStringLiteral("triangleCount"), c.triangleCount);
        co.insert(QStringLiteral("volumeCm3"), c.volumeCm3);
        colorsArr.append(co);
      }
      obj.insert(QStringLiteral("colorParts"), colorsArr);
    }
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
    const auto slot = obj.value(QStringLiteral("objectIndex"));
    rec.lastObjectIndex = slot.isUndefined() ? -1 : slot.toInt(-2);
    rec.params = obj.value(QStringLiteral("params")).toObject().toVariantMap();
    rec.initialParams = obj.value(QStringLiteral("initialParams")).toObject().toVariantMap();
    if (rec.initialParams.isEmpty())
      rec.initialParams = rec.params;
    rec.revision = std::max(1, obj.value(QStringLiteral("revision")).toInt(1));

    const QJsonArray schemaArr = obj.value(QStringLiteral("paramSchema")).toArray();
    for (const QJsonValue &sv : schemaArr) {
      const auto d = parseParamDescriptor(sv.toObject());
      if (!d.name.isEmpty())
        rec.paramSchema.append(d);
    }

    const QJsonArray colorArr = obj.value(QStringLiteral("colorParts")).toArray();
    for (const QJsonValue &cv : colorArr) {
      if (!cv.isObject())
        continue;
      const QJsonObject co = cv.toObject();
      CadColorPart part;
      part.index = co.value(QStringLiteral("index")).toInt(rec.colorParts.size());
      part.name = co.value(QStringLiteral("name")).toString();
      part.color = co.value(QStringLiteral("color")).toString();
      part.triangleCount = co.value(QStringLiteral("triangleCount")).toInt(0);
      part.volumeCm3 = co.value(QStringLiteral("volumeCm3")).toDouble(0.0);
      if (!part.name.isEmpty() || !part.color.isEmpty())
        rec.colorParts.append(std::move(part));
    }

    rec.geometry = parseGeometryCheck(obj.value(QStringLiteral("geometry")).toObject());
    // Never treat a file path supplied by an archive as a local sandbox artifact.
    recordsOut->append(rec);
  }
  return true;
}

}  // namespace CadProjectPersistence

}  // namespace OWzx
